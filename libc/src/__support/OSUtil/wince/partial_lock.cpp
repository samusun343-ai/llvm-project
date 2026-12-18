//===-- WinCE cross-process advisory locks ----------------------*- C++ -*-===//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//
// Emulated advisory locking across processes.  The device
// LockFileEx entry point exists but its semantics are unmeasured
// (fd.cpp), so exclusion is built from measured primitives: a
// named mutex serialises a small registry file in the temp
// directory; each entry is
//   F <hash> <type> <owner-token> <pid> <tick>   (flock)
//   R <hash> <type> <start> <len> <pid> <tick>   (record/lockf)
// A heartbeat thread refreshes this process's ticks every second;
// entries older than 5 s are stale (owner died without closing)
// and are reaped by the next acquirer.  Paths are hashed
// (case-folded, the volume is case-insensitive) so the registry
// stays small; a hash collision can only over-serialise two
// files, never under-serialise.  Limits: a process that stops
// heartbeating for >5 s (suspended/wedged) loses its locks;
// foreign (non-libc) processes do not participate.

#include "src/__support/OSUtil/wince/partial_lock.h"

#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/OSUtil/wince/process.h"
#include "src/string/memory_utils/inline_memcpy.h"

#include <stddef.h>
#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace {

[[maybe_unused]] size_t str_len(const char *s) {
  size_t n = 0;
  while (s[n] != '\0')
    ++n;
  return n;
}
uint64_t path_hash(const char *path) {
  uint64_t h = 1469598103934665603ULL;
  for (const char *p = path; *p != '\0'; ++p) {
    unsigned char c = static_cast<unsigned char>(*p);
    if (c >= 'A' && c <= 'Z')
      c = static_cast<unsigned char>(c - 'A' + 'a');
    if (c == '\\')
      c = '/';
    h ^= c;
    h *= 1099511628211ULL;
  }
  return h;
}

struct Entry {
  bool flock; // true=F, false=R
  uint64_t hash;
  int type; // flock 1/2; record 0=rd 1=wr
  uint64_t token; // flock description token; record: pid
  int64_t start;
  int64_t len; // 0 = to EOF (record)
  int32_t pid;
  uint32_t tick;
};
[[maybe_unused]] constexpr int MAX_ENTRIES = 256;
[[maybe_unused]] constexpr uint32_t STALE_MS = 5000;

HANDLE registry_mutex() {
  static const WCHAR name[] = {'w','i','n','c','e','-','l','o','c','k',
                               '-','r','e','g','i','s','t','r','y',0};
  return ::CreateMutexW(nullptr, 0, name);
}
bool lock_registry(HANDLE *out) {
  HANDLE mutex = registry_mutex();
  *out = mutex;
  if (mutex == nullptr)
    return false;
  DWORD rc = ::WaitForSingleObject(mutex, 3000);
  return rc == WAIT_OBJECT_0 || rc == 0x80u;
}
void unlock_registry(HANDLE mutex) {
  if (mutex != nullptr) {
    ::ReleaseMutex(mutex);
    ::CloseHandle(mutex);
  }
}
bool registry_path(char *buf, size_t cap) {
  char dir[512];
  if (temp_dir_path(dir, sizeof(dir)) == nullptr)
    return false;
  const char *leaf = "/.wince-lock-registry";
  size_t pos = 0;
  for (const char *p = dir; *p != '\0' && pos + 1 < cap; ++p)
    buf[pos++] = *p;
  for (const char *p = leaf; *p != '\0' && pos + 1 < cap; ++p)
    buf[pos++] = *p;
  buf[pos] = '\0';
  return true;
}
// Registry I/O goes through the fd layer, and fd.cpp's close
// path calls partial_lockf_drop() for every closed file --
// including the registry file load_entries/store_entries just
// opened.  Without a guard that nested drop re-enters here,
// opens and closes the registry again, and recurses until the
// stack overflows (the named mutex is recursive for its owning
// thread, so it does not stop this): the first close of any
// regular file crashed the process.  The registry file is an
// internal file, so its open/close must be invisible to the
// lock-drop hook, the same discipline as partial_link's
// in_link_hook and the mount table's in_mount_rewrite.
thread_local bool in_registry_io = false;
struct RegistryIoGuard {
  bool prev;
  RegistryIoGuard() : prev(in_registry_io) { in_registry_io = true; }
  ~RegistryIoGuard() { in_registry_io = prev; }
  RegistryIoGuard(const RegistryIoGuard &) = delete;
  RegistryIoGuard &operator=(const RegistryIoGuard &) = delete;
};

// Caller holds the registry mutex.
int load_entries(Entry *entries) {
  RegistryIoGuard guard;
  char path[640];
  if (!registry_path(path, sizeof(path)))
    return 0;
  // Heap, not stack: 64 KiB on the stack overflows small-stack
  // threads that close a file (and this layer's own 64 KiB
  // heartbeat thread) once the caller's Entry array is counted.
  constexpr size_t BUF_CAP = 65536;
  auto *buf = static_cast<char *>(heap_alloc(BUF_CAP));
  if (buf == nullptr)
    return 0;
  auto fd = fd_open_flags(AT_FDCWD_VALUE, path, O_RDONLY_V);
  if (!fd.has_value()) {
    heap_free(buf);
    return 0;
  }
  size_t len = 0;
  for (;;) {
    IoResult r = fd_read(fd.value(), buf + len, BUF_CAP - 1 - len);
    if (r.error != 0 || r.value == 0)
      break;
    len += r.value;
    if (len >= BUF_CAP - 1)
      break;
  }
  fd_close(fd.value());
  buf[len] = '\0';
  int count = 0;
  char *p = buf;
  while (*p != '\0' && count < MAX_ENTRIES) {
    char kind = *p;
    if (kind != 'F' && kind != 'R') {
      while (*p != '\0' && *p != '\n')
        ++p;
      if (*p == '\n')
        ++p;
      continue;
    }
    ++p;
    int64_t fields[7] = {};
    bool ok = true;
    for (int i = 0; i < 7 && ok; ++i) {
      while (*p == ' ')
        ++p;
      bool neg = false;
      if (*p == '-') {
        neg = true;
        ++p;
      }
      int64_t v = 0;
      bool any = false;
      // Hash/token are hex to keep them exact in text.
      if (i == 0 || (kind == 'F' && i == 2)) {
        uint64_t hv = 0;
        while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f')) {
          hv = hv * 16 + static_cast<uint64_t>(
                             *p <= '9' ? *p - '0' : *p - 'a' + 10);
          ++p;
          any = true;
        }
        fields[i] = static_cast<int64_t>(hv);
      } else {
        while (*p >= '0' && *p <= '9') {
          v = v * 10 + (*p - '0');
          ++p;
          any = true;
        }
        fields[i] = neg ? -v : v;
      }
      ok = any;
    }
    while (*p != '\0' && *p != '\n')
      ++p;
    if (*p == '\n')
      ++p;
    if (!ok)
      continue;
    Entry &e = entries[count++];
    e.flock = kind == 'F';
    e.hash = static_cast<uint64_t>(fields[0]);
    e.type = static_cast<int>(fields[1]);
    e.token = static_cast<uint64_t>(fields[2]);
    e.start = fields[3];
    e.len = fields[4];
    e.pid = static_cast<int32_t>(fields[5]);
    e.tick = static_cast<uint32_t>(fields[6]);
  }
  heap_free(buf);
  return count;
}
void append_int(char *buf, size_t *pos, size_t cap, int64_t v) {
  char digits[24];
  int nd = 0;
  bool neg = v < 0;
  uint64_t u = neg ? static_cast<uint64_t>(-(v + 1)) + 1
                   : static_cast<uint64_t>(v);
  do {
    digits[nd++] = static_cast<char>('0' + u % 10);
    u /= 10;
  } while (u != 0);
  if (neg && *pos + 1 < cap)
    buf[(*pos)++] = '-';
  while (nd > 0 && *pos + 1 < cap)
    buf[(*pos)++] = digits[--nd];
}
void append_hex(char *buf, size_t *pos, size_t cap, uint64_t v) {
  char digits[16];
  int nd = 0;
  do {
    digits[nd++] = "0123456789abcdef"[v & 15];
    v >>= 4;
  } while (v != 0);
  while (nd > 0 && *pos + 1 < cap)
    buf[(*pos)++] = digits[--nd];
}
// Caller holds the registry mutex.
bool store_entries(const Entry *entries, int count) {
  RegistryIoGuard guard;
  char path[640];
  if (!registry_path(path, sizeof(path)))
    return false;
  // Heap, not stack, as in load_entries; allocate before the
  // truncating open so an allocation failure leaves the
  // registry file intact.
  constexpr size_t BUF_CAP = 65536;
  auto *buf = static_cast<char *>(heap_alloc(BUF_CAP));
  if (buf == nullptr)
    return false;
  auto fd = fd_open_flags(AT_FDCWD_VALUE, path,
                          O_WRONLY_V | O_CREAT_V | O_TRUNC_V);
  if (!fd.has_value()) {
    heap_free(buf);
    return false;
  }
  size_t pos = 0;
  for (int i = 0; i < count; ++i) {
    const Entry &e = entries[i];
    if (pos + 128 >= BUF_CAP)
      break;
    buf[pos++] = e.flock ? 'F' : 'R';
    buf[pos++] = ' ';
    append_hex(buf, &pos, BUF_CAP, e.hash);
    buf[pos++] = ' ';
    append_int(buf, &pos, BUF_CAP, e.type);
    buf[pos++] = ' ';
    if (e.flock)
      append_hex(buf, &pos, BUF_CAP, e.token);
    else
      append_int(buf, &pos, BUF_CAP, static_cast<int64_t>(e.token));
    buf[pos++] = ' ';
    append_int(buf, &pos, BUF_CAP, e.start);
    buf[pos++] = ' ';
    append_int(buf, &pos, BUF_CAP, e.len);
    buf[pos++] = ' ';
    append_int(buf, &pos, BUF_CAP, e.pid);
    buf[pos++] = ' ';
    append_int(buf, &pos, BUF_CAP, e.tick);
    buf[pos++] = '\n';
  }
  size_t done = 0;
  bool ok = true;
  while (done < pos) {
    IoResult r = fd_write(fd.value(), buf + done, pos - done);
    if (r.error != 0 || r.value == 0) {
      ok = false;
      break;
    }
    done += r.value;
  }
  fd_close(fd.value());
  heap_free(buf);
  return ok;
}
int reap_stale(Entry *entries, int count) {
  uint32_t now = ::GetTickCount();
  int out = 0;
  for (int i = 0; i < count; ++i) {
    if (static_cast<uint32_t>(now - entries[i].tick) > STALE_MS &&
        entries[i].pid != proc_self_pid())
      continue;
    entries[out++] = entries[i];
  }
  return out;
}

// This process's held locks, for heartbeat refresh.
struct Held {
  bool flock;
  uint64_t hash;
  uint64_t token;
  int type;
  int64_t start;
  int64_t len;
};
Held held[128];
int held_count = 0;
CRITICAL_SECTION held_lock;
volatile int32_t held_lock_state = 0;
void lock_held() {
  if (held_lock_state != 2) {
    if (::InterlockedCompareExchange(&held_lock_state, 1, 0) == 0) {
      ::InitializeCriticalSection(&held_lock);
      ::InterlockedExchange(&held_lock_state, 2);
    } else {
      while (held_lock_state != 2)
        ::Sleep(1);
    }
  }
  ::EnterCriticalSection(&held_lock);
}
void unlock_held() { ::LeaveCriticalSection(&held_lock); }
HANDLE heartbeat_handle = nullptr;
DWORD heartbeat_thread(void *) {
  for (;;) {
    ::Sleep(1000);
    lock_held();
    if (held_count == 0) {
      unlock_held();
      continue;
    }
    Held snapshot[128];
    int n = held_count;
    inline_memcpy(snapshot, held, sizeof(Held) * n);
    unlock_held();
    HANDLE mutex = nullptr;
    if (!lock_registry(&mutex))
      continue;
    Entry entries[MAX_ENTRIES];
    int count = reap_stale(entries, load_entries(entries));
    uint32_t now = ::GetTickCount();
    for (int i = 0; i < count; ++i)
      if (entries[i].pid == proc_self_pid())
        entries[i].tick = now;
    // Re-add any of ours that were reaped while we slept.
    for (int i = 0; i < n && count < MAX_ENTRIES; ++i) {
      bool present = false;
      for (int j = 0; j < count; ++j)
        if (entries[j].flock == snapshot[i].flock &&
            entries[j].hash == snapshot[i].hash &&
            entries[j].token == snapshot[i].token &&
            entries[j].start == snapshot[i].start)
          present = true;
      if (!present)
        entries[count++] = {snapshot[i].flock, snapshot[i].hash,
                            snapshot[i].type, snapshot[i].token,
                            snapshot[i].start, snapshot[i].len,
                            proc_self_pid(), now};
    }
    store_entries(entries, count);
    unlock_registry(mutex);
  }
}
void ensure_heartbeat() {
  lock_held();
  if (heartbeat_handle == nullptr) {
    DWORD tid = 0;
    heartbeat_handle =
        ::CreateThread(nullptr, 64 * 1024, heartbeat_thread, nullptr, 0,
                       &tid);
  }
  unlock_held();
}
void held_add(bool flock, uint64_t hash, uint64_t token, int type,
              int64_t start, int64_t len) {
  lock_held();
  for (int i = 0; i < held_count; ++i)
    if (held[i].flock == flock && held[i].hash == hash &&
        held[i].token == token && held[i].start == start) {
      held[i].type = type;
      held[i].len = len;
      unlock_held();
      return;
    }
  if (held_count < 128)
    held[held_count++] = {flock, hash, token, type, start, len};
  unlock_held();
  ensure_heartbeat();
}
void held_remove(bool flock, uint64_t hash, uint64_t token, bool any_token) {
  lock_held();
  for (int i = 0; i < held_count;) {
    if (held[i].flock == flock && held[i].hash == hash &&
        (any_token || held[i].token == token))
      held[i] = held[--held_count];
    else
      ++i;
  }
  unlock_held();
}
uint64_t desc_token(void *desc) {
  // Description identity + pid: unique across processes even if
  // two processes allocate the refcount block at one address.
  return (static_cast<uint64_t>(static_cast<uint32_t>(proc_self_pid()))
          << 32) |
         static_cast<uint32_t>(reinterpret_cast<uintptr_t>(desc));
}
bool ranges_overlap(int64_t a_start, int64_t a_len, int64_t b_start,
                    int64_t b_len) {
  int64_t a_end = a_len == 0 ? -1 : a_start + a_len;
  int64_t b_end = b_len == 0 ? -1 : b_start + b_len;
  return (a_end < 0 || b_start < a_end) && (b_end < 0 || a_start < b_end);
}
} // namespace

int partial_flock(void *desc, const char *path, int operation) {
  int type = operation & (1 | 2 | 8);
  if (type != 1 && type != 2 && type != 8)
    return EINVAL;
  uint64_t hash = path_hash(path != nullptr ? path : "");
  uint64_t token = desc_token(desc);
  if (type == 8) {
    held_remove(true, hash, token, false);
    HANDLE mutex = nullptr;
    if (lock_registry(&mutex)) {
      Entry entries[MAX_ENTRIES];
      int count = reap_stale(entries, load_entries(entries));
      int out = 0;
      for (int i = 0; i < count; ++i)
        if (!(entries[i].flock && entries[i].hash == hash &&
              entries[i].token == token))
          entries[out++] = entries[i];
      store_entries(entries, out);
      unlock_registry(mutex);
    }
    return 0;
  }
  for (;;) {
    HANDLE mutex = nullptr;
    if (!lock_registry(&mutex))
      return EIO;
    Entry entries[MAX_ENTRIES];
    int count = reap_stale(entries, load_entries(entries));
    bool conflict = false;
    for (int i = 0; i < count; ++i) {
      const Entry &e = entries[i];
      if (!e.flock || e.hash != hash || e.token == token)
        continue;
      if (type == 2 || e.type == 2)
        conflict = true;
    }
    if (!conflict) {
      bool present = false;
      for (int i = 0; i < count; ++i)
        if (entries[i].flock && entries[i].hash == hash &&
            entries[i].token == token) {
          entries[i].type = type; // convert
          entries[i].tick = ::GetTickCount();
          present = true;
        }
      if (!present && count < MAX_ENTRIES)
        entries[count++] = {true, hash, type, token, 0, 0,
                            proc_self_pid(), ::GetTickCount()};
      bool ok = count <= MAX_ENTRIES && store_entries(entries, count);
      unlock_registry(mutex);
      if (!ok)
        return ENOLCK;
      held_add(true, hash, token, type, 0, 0);
      return 0;
    }
    unlock_registry(mutex);
    if ((operation & 4) != 0)
      return EWOULDBLOCK;
    ::Sleep(10);
  }
}
void partial_flock_release(void *desc) {
  if (in_registry_io)
    return; // internal registry fd close; see RegistryIoGuard
  uint64_t token = desc_token(desc);
  // Registry sweep by token (paths are not needed).
  lock_held();
  for (int i = 0; i < held_count;)
    if (held[i].flock && held[i].token == token)
      held[i] = held[--held_count];
    else
      ++i;
  unlock_held();
  HANDLE mutex = nullptr;
  if (lock_registry(&mutex)) {
    Entry entries[MAX_ENTRIES];
    int count = reap_stale(entries, load_entries(entries));
    int out = 0;
    for (int i = 0; i < count; ++i)
      if (!(entries[i].flock && entries[i].token == token))
        entries[out++] = entries[i];
    store_entries(entries, out);
    unlock_registry(mutex);
  }
}

int partial_lockf(const char *path, int cmd, int64_t start, int64_t len) {
  if (cmd < 0 || cmd > 3)
    return EINVAL;
  uint64_t hash = path_hash(path != nullptr ? path : "");
  int32_t self = proc_self_pid();
  if (cmd == 0) { // F_ULOCK
    held_remove(false, hash, static_cast<uint64_t>(self), false);
    HANDLE mutex = nullptr;
    if (lock_registry(&mutex)) {
      Entry entries[MAX_ENTRIES];
      int count = reap_stale(entries, load_entries(entries));
      int out = 0;
      for (int i = 0; i < count; ++i) {
        const Entry &e = entries[i];
        bool mine = !e.flock && e.hash == hash && e.pid == self &&
                    ranges_overlap(start, len, e.start, e.len);
        if (!mine)
          entries[out++] = entries[i];
      }
      store_entries(entries, out);
      unlock_registry(mutex);
    }
    return 0;
  }
  for (;;) {
    HANDLE mutex = nullptr;
    if (!lock_registry(&mutex))
      return EIO;
    Entry entries[MAX_ENTRIES];
    int count = reap_stale(entries, load_entries(entries));
    bool conflict = false;
    for (int i = 0; i < count; ++i) {
      const Entry &e = entries[i];
      if (e.flock || e.hash != hash || e.pid == self)
        continue;
      if (ranges_overlap(start, len, e.start, e.len))
        conflict = true; // lockf is exclusive (write) locks
    }
    if (cmd == 3) { // F_TEST
      unlock_registry(mutex);
      return conflict ? EACCES : 0;
    }
    if (!conflict) {
      if (count < MAX_ENTRIES)
        entries[count++] = {false, hash, 1,
                            static_cast<uint64_t>(self), start, len, self,
                            ::GetTickCount()};
      bool ok = store_entries(entries, count);
      unlock_registry(mutex);
      if (!ok)
        return ENOLCK;
      held_add(false, hash, static_cast<uint64_t>(self), 1, start, len);
      return 0;
    }
    unlock_registry(mutex);
    if (cmd == 2) // F_TLOCK
      return EACCES;
    ::Sleep(10);
  }
}
void partial_lockf_drop(const char *path) {
  if (path == nullptr || in_registry_io)
    return; // internal registry fd close; see RegistryIoGuard
  uint64_t hash = path_hash(path);
  held_remove(false, hash, 0, true);
  HANDLE mutex = nullptr;
  if (!lock_registry(&mutex))
    return;
  Entry entries[MAX_ENTRIES];
  int count = reap_stale(entries, load_entries(entries));
  int out = 0;
  for (int i = 0; i < count; ++i)
    if (!(!entries[i].flock && entries[i].hash == hash &&
          entries[i].pid == proc_self_pid()))
      entries[out++] = entries[i];
  store_entries(entries, out);
  unlock_registry(mutex);
}

int partial_record_lock(const char *path, int type, int64_t start,
                        int64_t len, bool blocking) {
  // type 0=rd 1=wr 2=unlock.  Cross-process POSIX record locks:
  // own locks never conflict; rd/rd never conflicts.
  uint64_t hash = path_hash(path != nullptr ? path : "");
  int32_t self = proc_self_pid();
  if (type == 2) {
    held_remove(false, hash, static_cast<uint64_t>(self), false);
    HANDLE mutex = nullptr;
    if (lock_registry(&mutex)) {
      Entry entries[MAX_ENTRIES];
      int count = reap_stale(entries, load_entries(entries));
      int out = 0;
      for (int i = 0; i < count; ++i) {
        const Entry &e = entries[i];
        bool mine = !e.flock && e.hash == hash && e.pid == self &&
                    ranges_overlap(start, len, e.start, e.len);
        if (!mine)
          entries[out++] = entries[i];
      }
      store_entries(entries, out);
      unlock_registry(mutex);
    }
    return 0;
  }
  for (;;) {
    HANDLE mutex = nullptr;
    if (!lock_registry(&mutex))
      return EIO;
    Entry entries[MAX_ENTRIES];
    int count = reap_stale(entries, load_entries(entries));
    bool conflict = false;
    for (int i = 0; i < count; ++i) {
      const Entry &e = entries[i];
      if (e.flock || e.hash != hash || e.pid == self)
        continue;
      if (type == 0 && e.type == 0)
        continue;
      if (ranges_overlap(start, len, e.start, e.len))
        conflict = true;
    }
    if (!conflict) {
      if (count < MAX_ENTRIES)
        entries[count++] = {false, hash, type,
                            static_cast<uint64_t>(self), start, len, self,
                            ::GetTickCount()};
      bool ok = store_entries(entries, count);
      unlock_registry(mutex);
      if (!ok)
        return ENOLCK;
      held_add(false, hash, static_cast<uint64_t>(self), type, start, len);
      return 0;
    }
    unlock_registry(mutex);
    if (!blocking)
      return EAGAIN;
    ::Sleep(10);
  }
}

int partial_record_conflict(const char *path, int type, int64_t start,
                            int64_t len, int *out_type,
                            int64_t *out_start, int64_t *out_len,
                            int32_t *out_pid) {
  uint64_t hash = path_hash(path != nullptr ? path : "");
  HANDLE mutex = nullptr;
  if (!lock_registry(&mutex))
    return 0;
  Entry entries[MAX_ENTRIES];
  int count = reap_stale(entries, load_entries(entries));
  int found = 0;
  for (int i = 0; i < count && !found; ++i) {
    const Entry &e = entries[i];
    if (e.flock || e.hash != hash || e.pid == proc_self_pid())
      continue;
    if (type == 0 && e.type == 0)
      continue; // read/read never conflicts
    if (!ranges_overlap(start, len, e.start, e.len))
      continue;
    if (out_type != nullptr)
      *out_type = e.type;
    if (out_start != nullptr)
      *out_start = e.start;
    if (out_len != nullptr)
      *out_len = e.len;
    if (out_pid != nullptr)
      *out_pid = e.pid;
    found = 1;
  }
  unlock_registry(mutex);
  return found;
}
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
