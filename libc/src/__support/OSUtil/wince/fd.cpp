//===-- WinCE fd table ------------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Ported from libc-min/src/file.c (stage L3 completes the table;
// see fd.h).  The unlink-to-trash emulation and its FSD-busy
// backoff carry measured device behaviour (QEMU posix-run9/10 in
// the libc-min record): MoveFileW moves in-use files on CE, a
// failed first MoveFileW poisons a rename-replace retry, and
// DeleteFileW can report a sharing violation for a just-renamed
// file whose handles are all closed.
//
//===----------------------------------------------------------------------===//

#include "src/__support/OSUtil/wince/fd.h"

#include "src/__support/OSUtil/wince/contracts.h"

#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/errno.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/OSUtil/wince/partial_link.h"
#include "src/__support/OSUtil/wince/partial_lock.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/string/memory_utils/inline_memcpy.h"

#include <stddef.h>
#include <stdint.h>

// Weak hooks into the socket layer (stage L5), as in libc-min:
// programs that never open a socket do not pull it (or a ws2
// import) into the link.  A SOCKET fd can only exist when that
// layer is linked, so the hooks are non-null whenever one does.
extern "C" {
__attribute__((weak)) int64_t __wince_socket_read(uintptr_t sock, void *buf,
                                                  size_t count, int *error);
__attribute__((weak)) int64_t __wince_socket_write(uintptr_t sock,
                                                   const void *buf,
                                                   size_t count, int *error);
__attribute__((weak)) int __wince_socket_close(uintptr_t sock);
__attribute__((weak)) int __wince_socket_set_nonblock(uintptr_t sock,
                                                      int nonblock);
// Weak hooks into the extension layer (ext.cpp): epoll/eventfd/
// inotify/timerfd/signalfd/kqueue/mqueue/pty fds (FdKind::EXT),
// plus notifications the fd table owes it.  Weak so programs that
// use none of those do not pull ext.cpp in; an EXT fd can only
// exist when that layer is linked.
// Canonical signatures live in ext_shim.h.  This side previously
// declared a four-argument read/write while ext.cpp defined five
// (nonblock before error), so &error landed in the nonblock slot.
__attribute__((weak)) int64_t __wince_ext_read(uintptr_t id, void *buf,
                                               size_t count, int nonblock,
                                               int *error);
__attribute__((weak)) int64_t __wince_ext_write(uintptr_t id,
                                                const void *buf,
                                                size_t count, int nonblock,
                                                int *error);
__attribute__((weak)) int __wince_ext_close(uintptr_t id);
// Mount-table rewrite (posix2_mount_ns.cpp) and landlock check
// (posix2_security.cpp), consulted by resolve_path()/open.  Weak:
// programs that never mount/restrict pull neither in.
__attribute__((weak)) char *__wince_posix2_mount_rewrite(const char *resolved,
                                                         int *readonly_out);
__attribute__((weak)) int __wince_posix2_path_check(const char *resolved,
                                                    int write_access);
__attribute__((weak)) void __wince_ext_fd_closed(int fd);
__attribute__((weak)) int __wince_ext_open_special(const char *resolved,
                                                   int flags, int *error);
__attribute__((weak)) void __wince_trace(const char *event, int32_t a,
                                         int32_t b);
// Weak hooks into the virtual console (complete.cpp), same
// pull-in discipline as the ext hooks above.
__attribute__((weak)) int64_t __wince_console_read(uintptr_t id, void *buf,
                                                   size_t count, int nonblock,
                                                   int *error);
__attribute__((weak)) int64_t __wince_console_write(uintptr_t id,
                                                    const void *buf,
                                                    size_t count, int *error);
__attribute__((weak)) int __wince_console_close(uintptr_t id);
// Weak hooks into the Partial layer (partial.cpp): RLIMIT_NOFILE /
// RLIMIT_FSIZE gates and rusage I/O accounting.
__attribute__((weak)) int __wince_partial_check_nofile(int open_count);
__attribute__((weak)) int __wince_partial_check_fsize(int64_t end_offset);
__attribute__((weak)) void __wince_partial_note_io(size_t bytes, int write);
}

namespace {
void trace_event(const char *event, int32_t a, int32_t b) {
  if (__wince_trace != nullptr)
    __wince_trace(event, a, b);
}
} // namespace

namespace LIBC_NAMESPACE_DECL {
namespace wince {
void fifo_partner_closed(uintptr_t sock);
namespace {

struct FdEntry {
  FdKind kind = FdKind::FREE;
  HANDLE handle = nullptr;
  uintptr_t sock = ~uintptr_t(0); // SOCKET only
  char *path = nullptr; // resolved absolute '/'-path for FILE/DIR
  int *refcount = nullptr; // shared by dup'd slots; null = unshared
  int flags = 0;
  bool append = false;
  bool nonblock = false;
  bool readable = false;
  bool writable = false;
  bool shutdown_rd = false; // SOCKET only
  bool shutdown_wr = false; // SOCKET only
  HANDLE pipe_in = nullptr; // PIPE_FILE only: read-side data handle
  int64_t pipe_offset = 0;  // PIPE_FILE only: read position
  bool pipe_reversed = false; // PIPE_FILE parent side (see fd.h)
  bool pipe_unix = false; // PIPE_FILE inherited AF_UNIX end (fd.h)
  void *heartbeat = nullptr; // PIPE_FILE only: PipeHeartbeat*
};

FdEntry fd_table[MAX_FDS];

// The table is mutated from application threads and from the
// spawn pipe-proxy threads (which close their dup'd pipe end
// when the child reaches EOF), so slot claim/release/dup are
// serialised.  The lock is only held for table surgery, never
// across I/O: release detaches the entry under the lock and
// disposes of it (CloseHandle/closesocket/heap frees and the
// ext notification) after unlocking.  Lazily initialised,
// same pattern as heap.cpp.
CRITICAL_SECTION fd_lock;
volatile int32_t fd_lock_state = 0; // 0=uninit 1=initing 2=ready

void lock_fd_table() {
  if (fd_lock_state != 2) {
    if (::InterlockedCompareExchange(&fd_lock_state, 1, 0) == 0) {
      ::InitializeCriticalSection(&fd_lock);
      ::InterlockedExchange(&fd_lock_state, 2);
    } else {
      while (fd_lock_state != 2)
        ::Sleep(0);
    }
  }
  ::EnterCriticalSection(&fd_lock);
}

void unlock_fd_table() { ::LeaveCriticalSection(&fd_lock); }

// Shared-description refcounts are bumped/dropped from
// whichever thread closes or dups a slot; keep the updates
// atomic so a concurrent close cannot lose one and either
// leak the description or free it twice.
int32_t refcount_dec(int *rc) {
  return ::InterlockedDecrement(reinterpret_cast<volatile int32_t *>(rc));
}
void refcount_inc(int *rc) {
  ::InterlockedIncrement(reinterpret_cast<volatile int32_t *>(rc));
}

char *cwd_utf8 = nullptr; // normalised '/'-path, no trailing '/'
                          // except root "/"
char *root_utf8 = nullptr; // chroot root, nullptr = "/" 

size_t str_len(const char *s) {
  size_t n = 0;
  while (s[n] != '\0')
    ++n;
  return n;
}

bool str_eq(const char *a, const char *b) {
  size_t i = 0;
  while (a[i] != '\0' && a[i] == b[i])
    ++i;
  return a[i] == b[i];
}

// The volume is case-insensitive; compare ASCII-folded.
bool path_equal_ci(const char *a, const char *b) {
  for (;; ++a, ++b) {
    unsigned char ca = static_cast<unsigned char>(*a);
    unsigned char cb = static_cast<unsigned char>(*b);
    if (ca >= 'A' && ca <= 'Z')
      ca = static_cast<unsigned char>(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z')
      cb = static_cast<unsigned char>(cb - 'A' + 'a');
    if (ca != cb)
      return false;
    if (ca == '\0')
      return true;
  }
}

char *str_dup(const char *s) {
  size_t n = str_len(s);
  auto *out = static_cast<char *>(heap_alloc(n + 1));
  if (out == nullptr)
    return nullptr;
  inline_memcpy(out, s, n + 1);
  return out;
}

void clear_entry(FdEntry &e) {
  e.kind = FdKind::FREE;
  e.handle = nullptr;
  e.sock = ~uintptr_t(0);
  e.path = nullptr;
  e.refcount = nullptr;
  e.flags = 0;
  e.append = false;
  e.nonblock = false;
  e.readable = false;
  e.writable = false;
  e.shutdown_rd = false;
  e.shutdown_wr = false;
  e.pipe_in = nullptr;
  e.pipe_offset = 0;
  e.pipe_reversed = false;
  e.pipe_unix = false;
  e.heartbeat = nullptr;
}

// Advisory locks, process-local.  Record locks are keyed by
// resolved path with POSIX self-semantics (a process never
// conflicts with itself; closing any fd for the file drops them).
// flock locks are keyed by open-file-description identity (the
// shared refcount block, allocated on first flock so dup shares).
// Cross-process exclusion is NOT provided: the device LockFileEx
// entry point exists but its semantics are unmeasured.
[[maybe_unused]] constexpr int MAX_LOCKS = 64;
struct RecLock {
  char *path = nullptr;
  int type = 0;
  int64_t start = 0;
  int64_t len = 0; // 0 = to EOF
};
RecLock rec_locks[MAX_LOCKS];
struct FlockEntry {
  void *desc = nullptr; // refcount block of the owning description
  char *path = nullptr;
  int type = 0; // LOCK_SH / LOCK_EX
};
FlockEntry flock_table[MAX_LOCKS];

void drop_rec_locks(const char *path) {
  if (path == nullptr)
    return;
  partial_lockf_drop(path);
  for (int i = 0; i < MAX_LOCKS; ++i)
    if (rec_locks[i].path != nullptr && str_eq(rec_locks[i].path, path)) {
      heap_free(rec_locks[i].path);
      rec_locks[i].path = nullptr;
    }
}

void drop_flocks(void *desc) {
  if (desc == nullptr)
    return;
  partial_flock_release(desc);
  for (int i = 0; i < MAX_LOCKS; ++i)
    if (flock_table[i].desc == desc) {
      heap_free(flock_table[i].path);
      flock_table[i].path = nullptr;
      flock_table[i].desc = nullptr;
    }
}

void pending_delete_handle_closed(HANDLE handle);
void sweep_pending_deletes(bool with_retry);

// --- PIPE_FILE (spawn pipe proxy, child side) -------------------
// See FdKind::PIPE_FILE in fd.h.  Raw HANDLEs and stack paths:
// reads/writes run on application threads, the heartbeat thread
// must not touch the fd table or the heap.
bool pipe_path_into(char *out, size_t cap, const char *base,
                    const char *suffix) {
  size_t bl = str_len(base), sl = str_len(suffix);
  if (bl + sl + 1 > cap)
    return false;
  inline_memcpy(out, base, bl);
  inline_memcpy(out + bl, suffix, sl + 1);
  return true;
}

HANDLE pipe_open_raw(const char *path, DWORD access) {
  int error = 0;
  WCHAR *wide = resolved_to_utf16(path, &error);
  if (wide == nullptr)
    return INVALID_HANDLE_VALUE;
  HANDLE handle = ::CreateFileW(wide, access,
                                FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr, OPEN_ALWAYS, 0, nullptr);
  heap_free(wide);
  return handle;
}

bool pipe_marker_exists(const char *base, const char *suffix) {
  char path[MAX_PATH_UTF8];
  if (!pipe_path_into(path, sizeof(path), base, suffix))
    return false;
  int error = 0;
  WCHAR *wide = resolved_to_utf16(path, &error);
  if (wide == nullptr)
    return false;
  DWORD attrs = ::GetFileAttributesW(wide);
  heap_free(wide);
  return attrs != INVALID_FILE_ATTRIBUTES;
}

void pipe_touch_marker(const char *base, const char *suffix) {
  char path[MAX_PATH_UTF8];
  if (!pipe_path_into(path, sizeof(path), base, suffix))
    return;
  HANDLE handle = pipe_open_raw(path, GENERIC_WRITE);
  if (handle != INVALID_HANDLE_VALUE)
    ::CloseHandle(handle);
}

// No child heartbeat thread: the parent proxy watches the
// child process handle directly (process.cpp).

int dispose_detached(int fd, FdEntry &e);

int release_slot(int fd) {
  // Detach first: the slot number is free for reuse as soon as
  // this returns (POSIX close semantics), and no other thread
  // may observe or dispose of the same entry.  Callers that
  // need to keep a description alive across the owner's close
  // (the spawn pipe proxy) hold their own dup'd slot; an extra
  // refcount on the owner's slot cannot do that job, because
  // the owner's close clears the slot and a later fd_close on
  // the same number then closes whatever unrelated fd reused
  // it -- measured as the intermittent whole-process wedge on
  // repeated Command::output() spawns.
  lock_fd_table();
  FdEntry detached = fd_table[fd];
  clear_entry(fd_table[fd]);
  unlock_fd_table();
  return dispose_detached(fd, detached);
}

// Dispose of an entry already detached from its slot (the
// number may already have been reused).  Shared by close and
// by dup2's occupant replacement.
int dispose_detached(int fd, FdEntry &e) {
  drop_rec_locks(e.path);
  if (e.refcount != nullptr && refcount_dec(e.refcount) > 0)
    return 0;
  int rc = 0;
  if (e.kind == FdKind::FILE && e.handle != nullptr) {
    HANDLE handle = e.handle;
    if (!::CloseHandle(handle))
      rc = last_errno();
    pending_delete_handle_closed(handle);
  } else if (e.kind == FdKind::SOCKET && __wince_socket_close != nullptr) {
    trace_event("dispose-sock-begin", fd, 0);
    fifo_partner_closed(e.sock);
    rc = __wince_socket_close(e.sock);
    trace_event("dispose-sock-end", fd, rc);
  } else if (e.kind == FdKind::EXT && __wince_ext_close != nullptr) {
    rc = __wince_ext_close(e.sock);
  } else if (e.kind == FdKind::VIRTUAL_CONSOLE &&
             __wince_console_close != nullptr) {
    rc = __wince_console_close(e.sock);
  } else if (e.kind == FdKind::PIPE_FILE) {
    // Last reference: EOF for the peer's reader.  The data is
    // already in the write-side file (writes append
    // synchronously), so the marker can go out immediately.
    // A read-only end sends no EOF: it never wrote, and the
    // peer's EOF is the writer end's close, not this one.
    if (e.path != nullptr && e.writable)
      pipe_touch_marker(e.path, e.pipe_reversed ? ".in.eof" : ".out.eof");
    if (e.pipe_in != nullptr)
      ::CloseHandle(e.pipe_in);
    if (e.handle != nullptr)
      ::CloseHandle(e.handle);
  }
  if (__wince_ext_fd_closed != nullptr)
    __wince_ext_fd_closed(fd);
  drop_flocks(e.refcount);
  heap_free(e.path);
  heap_free(e.refcount);
  return rc;
}

// Fold "." / ".." / duplicate separators in an absolute path.
// Input separators may be '/' or '\\'; output uses '/'.
char *normalise_absolute(const char *joined, int *error) {
  size_t len = str_len(joined);
  if (len + 1 > MAX_PATH_UTF8) {
    *error = ENAMETOOLONG;
    return nullptr;
  }
  char work[MAX_PATH_UTF8];
  inline_memcpy(work, joined, len + 1);
  for (size_t i = 0; i < len; ++i)
    if (work[i] == '\\')
      work[i] = '/';

  const char *comp[256];
  size_t ncomp = 0;
  char *p = work;
  while (*p != '\0') {
    while (*p == '/')
      ++p;
    if (*p == '\0')
      break;
    char *start = p;
    while (*p != '\0' && *p != '/')
      ++p;
    if (*p == '/')
      *p++ = '\0';
    if (str_eq(start, "."))
      continue;
    if (str_eq(start, "..")) {
      if (ncomp > 0)
        --ncomp;
      continue;
    }
    if (ncomp >= sizeof(comp) / sizeof(comp[0])) {
      *error = ENAMETOOLONG;
      return nullptr;
    }
    comp[ncomp++] = start;
  }

  size_t out_len = 1; // leading '/'
  for (size_t i = 0; i < ncomp; ++i)
    out_len += str_len(comp[i]) + 1;
  auto *out = static_cast<char *>(heap_alloc(out_len + 1));
  if (out == nullptr) {
    *error = ENOMEM;
    return nullptr;
  }
  size_t pos = 0;
  if (ncomp == 0)
    out[pos++] = '/';
  for (size_t i = 0; i < ncomp; ++i) {
    out[pos++] = '/';
    size_t n = str_len(comp[i]);
    inline_memcpy(out + pos, comp[i], n);
    pos += n;
  }
  out[pos] = '\0';
  return out;
}

int alloc_fd() {
  if (__wince_partial_check_nofile != nullptr) {
    int open_count = 0;
    for (int i = 0; i < MAX_FDS; ++i)
      if (fd_table[i].kind != FdKind::FREE &&
          fd_table[i].kind != FdKind::RESERVED)
        ++open_count;
    if (__wince_partial_check_nofile(open_count) != 0)
      return -1;
  }
  lock_fd_table();
  int fd = -1;
  for (int i = 0; i < MAX_FDS; ++i)
    if (fd_table[i].kind == FdKind::FREE) {
      fd_table[i].kind = FdKind::RESERVED;
      fd = i;
      break;
    }
  unlock_fd_table();
  return fd;
}

// Give back a slot claimed by alloc_fd() when filling it
// fails, so the reservation does not leak the number.
void release_reservation(int fd) {
  lock_fd_table();
  if (fd_table[fd].kind == FdKind::RESERVED)
    clear_entry(fd_table[fd]);
  unlock_fd_table();
}

char *join_resolve(const char *base, const char *path, int *error) {
  size_t base_len = str_len(base);
  size_t path_len = str_len(path);
  if (base_len + 1 + path_len + 1 > MAX_PATH_UTF8) {
    *error = ENAMETOOLONG;
    return nullptr;
  }
  char joined[MAX_PATH_UTF8];
  inline_memcpy(joined, base, base_len);
  joined[base_len] = '/';
  inline_memcpy(joined + base_len + 1, path, path_len + 1);
  return normalise_absolute(joined, error);
}

bool is_sharing_error(DWORD err) {
  return err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION;
}

// DeleteFileW retrying a sharing/lock violation with backoff
// (total ~1.3s).  Returns true on success.
bool delete_wide_retry(const WCHAR *wide, DWORD *err_out) {
  static const DWORD backoff_ms[] = {5, 10, 20, 40, 80, 160, 320, 640};
  for (size_t i = 0;; ++i) {
    if (::DeleteFileW(wide))
      return true;
    DWORD err = ::GetLastError();
    if (!is_sharing_error(err) ||
        i >= sizeof(backoff_ms) / sizeof(backoff_ms[0])) {
      *err_out = err;
      return false;
    }
    ::Sleep(backoff_ms[i]);
  }
}

bool delete_resolved_retry(const char *resolved, bool with_retry) {
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return false;
  DWORD err = 0;
  bool ok;
  if (with_retry) {
    ok = delete_wide_retry(wide, &err);
  } else {
    ok = ::DeleteFileW(wide) != 0;
    err = ::GetLastError();
  }
  heap_free(wide);
  // Already gone is as good as deleted for trash bookkeeping.
  return ok || err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
}

struct PendingDelete {
  char *trash_path; // resolved '/'-path inside the trash dir
  HANDLE *handles;  // distinct handles open at unlink time
  size_t handle_count;
  PendingDelete *next;
};
PendingDelete *pending_deletes = nullptr;
unsigned trash_counter = 0;

void sweep_pending_deletes(bool with_retry) {
  PendingDelete **link = &pending_deletes;
  while (*link != nullptr) {
    PendingDelete *entry = *link;
    if (entry->handle_count == 0 &&
        delete_resolved_retry(entry->trash_path, with_retry)) {
      *link = entry->next;
      heap_free(entry->trash_path);
      heap_free(entry->handles);
      heap_free(entry);
    } else {
      link = &entry->next;
    }
  }
}

void pending_delete_handle_closed(HANDLE handle) {
  for (PendingDelete *entry = pending_deletes; entry != nullptr;
       entry = entry->next) {
    for (size_t i = 0; i < entry->handle_count; ++i) {
      if (entry->handles[i] == handle) {
        entry->handles[i] = entry->handles[--entry->handle_count];
        break;
      }
    }
  }
  sweep_pending_deletes(false);
}

// Trash directory at the root of the file's volume: the first path
// component is the volume on CE ("/Storage Card/..."), so the
// rename stays on one volume and the file leaves its directory at
// once.  Created on demand and left behind (empty) for reuse.
char *make_trash_path(const char *resolved) {
  const char *base = resolved;
  for (const char *p = resolved; *p != '\0'; ++p)
    if (*p == '/')
      base = p + 1;
  if (base[0] == '\0')
    return nullptr;

  char dir[MAX_PATH_UTF8];
  const char *second = nullptr;
  for (const char *p = resolved + 1; *p != '\0'; ++p)
    if (*p == '/') {
      second = p;
      break;
    }
  size_t dir_len;
  if (second == nullptr) {
    const char root_trash[] = "/.wince-trash";
    dir_len = sizeof(root_trash) - 1;
    inline_memcpy(dir, root_trash, dir_len + 1);
  } else {
    size_t volume_len = static_cast<size_t>(second - resolved);
    const char suffix[] = "/.wince-trash";
    if (volume_len + sizeof(suffix) > sizeof(dir))
      return nullptr;
    inline_memcpy(dir, resolved, volume_len);
    inline_memcpy(dir + volume_len, suffix, sizeof(suffix));
    dir_len = volume_len + sizeof(suffix) - 1;
  }
  int error = 0;
  WCHAR *wide_dir = resolved_to_utf16(dir, &error);
  if (wide_dir == nullptr)
    return nullptr;
  ::CreateDirectoryW(wide_dir, nullptr); // exists is fine
  heap_free(wide_dir);

  for (int attempt = 0; attempt < 64; ++attempt) {
    // "<dir>/<base>.<tick>.<counter>" without snprintf (OS layer
    // must not depend on printf entrypoints).
    char candidate[MAX_PATH_UTF8];
    size_t pos = 0;
    auto append = [&](const char *s) {
      size_t n = str_len(s);
      if (pos + n + 1 > sizeof(candidate))
        return false;
      inline_memcpy(candidate + pos, s, n);
      pos += n;
      candidate[pos] = '\0';
      return true;
    };
    auto append_uint = [&](unsigned long v) {
      char digits[16];
      size_t n = 0;
      if (v == 0)
        digits[n++] = '0';
      while (v != 0) {
        digits[n++] = static_cast<char>('0' + v % 10);
        v /= 10;
      }
      for (size_t i = 0; i < n / 2; ++i) {
        char t = digits[i];
        digits[i] = digits[n - 1 - i];
        digits[n - 1 - i] = t;
      }
      digits[n] = '\0';
      return append(digits);
    };
    (void)dir_len;
    if (!append(dir) || !append("/") || !append(base) || !append(".") ||
        !append_uint(::GetTickCount()) || !append(".") ||
        !append_uint(trash_counter++))
      return nullptr;
    WCHAR *wide = resolved_to_utf16(candidate, &error);
    if (wide == nullptr)
      return nullptr;
    DWORD attrs = ::GetFileAttributesW(wide);
    heap_free(wide);
    if (attrs == INVALID_FILE_ATTRIBUTES)
      return str_dup(candidate);
  }
  return nullptr;
}

bool move_to_trash(const char *resolved, char **trash_out, DWORD *err_out) {
  char *trash = make_trash_path(resolved);
  if (trash == nullptr) {
    *err_out = ERROR_NOT_ENOUGH_MEMORY;
    return false;
  }
  int error = 0;
  WCHAR *wide_old = resolved_to_utf16(resolved, &error);
  WCHAR *wide_new =
      wide_old != nullptr ? resolved_to_utf16(trash, &error) : nullptr;
  if (wide_old == nullptr || wide_new == nullptr) {
    heap_free(wide_old);
    heap_free(wide_new);
    heap_free(trash);
    *err_out = ERROR_NOT_ENOUGH_MEMORY;
    return false;
  }
  static const DWORD backoff_ms[] = {5, 10, 20, 40, 80};
  bool ok = false;
  DWORD err = 0;
  for (size_t i = 0;; ++i) {
    if (::MoveFileW(wide_old, wide_new)) {
      ok = true;
      break;
    }
    err = ::GetLastError();
    if (!is_sharing_error(err) ||
        i >= sizeof(backoff_ms) / sizeof(backoff_ms[0]))
      break;
    ::Sleep(backoff_ms[i]);
  }
  heap_free(wide_old);
  heap_free(wide_new);
  if (!ok) {
    heap_free(trash);
    *err_out = err;
    return false;
  }
  *trash_out = trash;
  return true;
}

size_t collect_open_handles(const char *resolved, HANDLE *out, size_t cap) {
  size_t count = 0;
  for (int i = 0; i < MAX_FDS; ++i) {
    if (fd_table[i].kind != FdKind::FILE || fd_table[i].path == nullptr ||
        !path_equal_ci(fd_table[i].path, resolved))
      continue;
    size_t j = 0;
    while (j < count && out[j] != fd_table[i].handle)
      ++j;
    if (j == count && count < cap)
      out[count++] = fd_table[i].handle;
  }
  return count;
}

bool register_pending_delete(char *trash_path, const HANDLE *handles,
                             size_t handle_count) {
  auto *entry = static_cast<PendingDelete *>(heap_alloc(sizeof(PendingDelete)));
  if (entry == nullptr)
    return false;
  entry->handles = nullptr;
  if (handle_count > 0) {
    entry->handles =
        static_cast<HANDLE *>(heap_alloc(handle_count * sizeof(HANDLE)));
    if (entry->handles == nullptr) {
      heap_free(entry);
      return false;
    }
    inline_memcpy(entry->handles, handles, handle_count * sizeof(HANDLE));
  }
  entry->trash_path = trash_path;
  entry->handle_count = handle_count;
  entry->next = pending_deletes;
  pending_deletes = entry;
  return true;
}

// Point open fd slots at the new name after a rename (exact match
// or under a renamed directory), so path-backed operations follow
// the file.  dup'd slots share one path allocation; retarget each
// allocation once.
void retarget_fd_paths(const char *old_resolved, const char *new_resolved) {
  size_t old_len = str_len(old_resolved);
  auto **seen_old =
      static_cast<char **>(heap_alloc(MAX_FDS * sizeof(char *)));
  auto **seen_new =
      static_cast<char **>(heap_alloc(MAX_FDS * sizeof(char *)));
  if (seen_old == nullptr || seen_new == nullptr) {
    heap_free(seen_old);
    heap_free(seen_new);
    return;
  }
  size_t seen_count = 0;
  for (int i = 0; i < MAX_FDS; ++i) {
    char *path = fd_table[i].path;
    if (path == nullptr ||
        (fd_table[i].kind != FdKind::FILE && fd_table[i].kind != FdKind::DIR))
      continue;
    size_t j = 0;
    while (j < seen_count && seen_old[j] != path)
      ++j;
    if (j < seen_count) {
      fd_table[i].path = seen_new[j];
      continue;
    }
    bool under = false;
    for (size_t k = 0; k < old_len; ++k) {
      unsigned char ca = static_cast<unsigned char>(path[k]);
      unsigned char cb = static_cast<unsigned char>(old_resolved[k]);
      if (ca >= 'A' && ca <= 'Z')
        ca = static_cast<unsigned char>(ca - 'A' + 'a');
      if (cb >= 'A' && cb <= 'Z')
        cb = static_cast<unsigned char>(cb - 'A' + 'a');
      if (ca != cb)
        break;
      if (k + 1 == old_len)
        under = path[old_len] == '\0' || path[old_len] == '/';
    }
    if (!under)
      continue;
    size_t suffix_len = str_len(path + old_len);
    size_t new_len = str_len(new_resolved);
    auto *fresh = static_cast<char *>(heap_alloc(new_len + suffix_len + 1));
    if (fresh == nullptr)
      continue; // keep the stale path rather than fail the rename
    inline_memcpy(fresh, new_resolved, new_len);
    inline_memcpy(fresh + new_len, path + old_len, suffix_len + 1);
    seen_old[seen_count] = path;
    seen_new[seen_count] = fresh;
    ++seen_count;
    fd_table[i].path = fresh;
    heap_free(path);
  }
  heap_free(seen_old);
  heap_free(seen_new);
}

} // namespace

const char *cwd() { return cwd_utf8 != nullptr ? cwd_utf8 : "/"; }

const char *root_prefix() { return root_utf8 != nullptr ? root_utf8 : "/"; }

bool is_special_path(const char *resolved, const char *special) {
  if (str_eq(resolved, special))
    return true;
  const char *root = root_prefix();
  if (str_eq(root, "/"))
    return false;
  size_t root_len = str_len(root);
  size_t i = 0;
  while (i < root_len && resolved[i] == root[i])
    ++i;
  return i == root_len && str_eq(resolved + root_len, special);
}

char *visible_path_dup(const char *resolved) {
  const char *root = root_prefix();
  if (str_eq(root, "/"))
    return str_dup(resolved);
  size_t root_len = str_len(root);
  size_t i = 0;
  while (i < root_len && resolved[i] == root[i])
    ++i;
  if (i != root_len || (resolved[root_len] != '\0' &&
                        resolved[root_len] != '/'))
    return str_dup("/");
  if (resolved[root_len] == '\0')
    return str_dup("/");
  return str_dup(resolved + root_len);
}

int chroot_path(const char *path) {
  int rc = validate_components(path);
  if (rc != 0)
    return rc;
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return error;
  if (!str_eq(resolved, "/")) {
    WCHAR *wide = resolved_to_utf16(resolved, &error);
    if (wide == nullptr) {
      heap_free(resolved);
      return error;
    }
    DWORD attrs = ::GetFileAttributesW(wide);
    heap_free(wide);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
      heap_free(resolved);
      return last_errno();
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
      heap_free(resolved);
      return ENOTDIR;
    }
  }
  heap_free(root_utf8);
  root_utf8 = str_eq(resolved, "/") ? nullptr : resolved;
  if (root_utf8 == nullptr)
    heap_free(resolved);
  return 0;
}

namespace {
// Virtual mount table (posix2_mount_ns.cpp): rewrite a resolved
// path through the longest matching mountpoint.  Weak hook, so
// mount-free programs pull nothing in.
char *apply_mounts(char *resolved) {
  if (resolved == nullptr || __wince_posix2_mount_rewrite == nullptr)
    return resolved;
  int readonly = 0;
  char *rewritten = __wince_posix2_mount_rewrite(resolved, &readonly);
  if (rewritten == nullptr)
    return resolved;
  heap_free(resolved);
  return rewritten;
}
} // namespace

char *resolve_path_unmounted(const char *path, int *error) {
  if (path == nullptr || path[0] == '\0') {
    *error = ENOENT;
    return nullptr;
  }
  if (path[0] == '/' || path[0] == '\\') {
    // Normalise first (".." clamps at "/"), then prefix the
    // chroot root, so ".." can never escape the root.
    char *normal = normalise_absolute(path, error);
    if (normal == nullptr || root_utf8 == nullptr)
      return normal;
    if (str_eq(normal, "/")) {
      heap_free(normal);
      return str_dup(root_utf8);
    }
    char *joined = join_resolve(root_utf8, normal + 1, error);
    heap_free(normal);
    return joined;
  }
  return join_resolve(cwd(), path, error);
}

char *resolve_path(const char *path, int *error) {
  return apply_mounts(resolve_path_unmounted(path, error));
}

char *resolve_at(int dirfd, const char *path, int *error) {
  if (path == nullptr || path[0] == '\0') {
    *error = ENOENT;
    return nullptr;
  }
  if (dirfd == AT_FDCWD_VALUE || path[0] == '/' || path[0] == '\\')
    return resolve_path(path, error);
  if (dirfd < 0 || dirfd >= MAX_FDS || fd_table[dirfd].kind == FdKind::FREE) {
    *error = EBADF;
    return nullptr;
  }
  if (fd_table[dirfd].kind != FdKind::DIR || fd_table[dirfd].path == nullptr) {
    *error = ENOTDIR;
    return nullptr;
  }
  return apply_mounts(join_resolve(fd_table[dirfd].path, path, error));
}

WCHAR *resolved_to_utf16(const char *resolved, int *error) {
  size_t len = str_len(resolved);
  if (len + 1 > MAX_PATH_UTF8) {
    *error = ENAMETOOLONG;
    return nullptr;
  }
  char backslash[MAX_PATH_UTF8];
  inline_memcpy(backslash, resolved, len + 1);
  for (size_t i = 0; i < len; ++i)
    if (backslash[i] == '/')
      backslash[i] = '\\';
  size_t units = __wince_utf8_to_utf16_len(backslash);
  auto *out = static_cast<WCHAR *>(heap_alloc((units + 1) * sizeof(WCHAR)));
  if (out == nullptr) {
    *error = ENOMEM;
    return nullptr;
  }
  __wince_utf8_to_utf16(out, units + 1, backslash);
  return out;
}

int validate_components(const char *path) {
  if (path == nullptr || path[0] == '\0')
    return ENOENT;
  char *prefix =
      str_dup((path[0] == '/' || path[0] == '\\') ? root_prefix() : cwd());
  if (prefix == nullptr)
    return ENOMEM;
  if (str_len(path) + 1 > MAX_PATH_UTF8) {
    heap_free(prefix);
    return ENAMETOOLONG;
  }
  char work[MAX_PATH_UTF8];
  inline_memcpy(work, path, str_len(path) + 1);
  for (size_t i = 0; work[i] != '\0'; ++i)
    if (work[i] == '\\')
      work[i] = '/';
  char *p = work;
  int rc = 0;
  while (rc == 0 && *p != '\0') {
    while (*p == '/')
      ++p;
    if (*p == '\0')
      break;
    char *comp = p;
    while (*p != '\0' && *p != '/')
      ++p;
    bool last = true;
    if (*p == '/') {
      *p++ = '\0';
      const char *rest = p;
      while (*rest == '/')
        ++rest;
      last = *rest == '\0';
    }
    if (str_eq(comp, "."))
      continue;
    if (str_eq(comp, "..")) {
      char *slash = nullptr;
      for (char *q = prefix; *q != '\0'; ++q)
        if (*q == '/')
          slash = q;
      if (slash != nullptr && slash != prefix)
        *slash = '\0';
      else {
        prefix[0] = '/';
        prefix[1] = '\0';
      }
      continue;
    }
    int error = 0;
    char *normal = join_resolve(prefix, comp, &error);
    if (normal == nullptr) {
      rc = error;
      break;
    }
    WCHAR *wide = resolved_to_utf16(normal, &error);
    if (wide == nullptr) {
      heap_free(normal);
      rc = error;
      break;
    }
    DWORD attrs = ::GetFileAttributesW(wide);
    heap_free(wide);
    if (attrs == INVALID_FILE_ATTRIBUTES && !str_eq(normal, "/") &&
        !is_special_path(normal, "/dev") &&
        !is_special_path(normal, "/proc") &&
        !is_special_path(normal, "/proc/self")) {
      heap_free(normal);
      rc = last_errno();
      break;
    }
    if (!last && !str_eq(normal, "/") &&
        !is_special_path(normal, "/dev") &&
        !is_special_path(normal, "/proc") &&
        !is_special_path(normal, "/proc/self") &&
        (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
      heap_free(normal);
      rc = ENOTDIR;
      break;
    }
    heap_free(prefix);
    prefix = normal;
  }
  heap_free(prefix);
  return rc;
}

int set_cwd(const char *path) {
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return error;
  heap_free(cwd_utf8);
  cwd_utf8 = resolved;
  return 0;
}

int chdir_path(const char *path) {
  int rc = validate_components(path);
  if (rc != 0)
    return rc;
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return error;
  if (!str_eq(resolved, "/")) {
    WCHAR *wide = resolved_to_utf16(resolved, &error);
    if (wide == nullptr) {
      heap_free(resolved);
      return error;
    }
    DWORD attrs = ::GetFileAttributesW(wide);
    heap_free(wide);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
      heap_free(resolved);
      return last_errno();
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
      heap_free(resolved);
      return ENOTDIR;
    }
  }
  heap_free(cwd_utf8);
  cwd_utf8 = resolved;
  return 0;
}

void fd_init(const char *module_path_utf8) {
  for (int i = 0; i < MAX_FDS; ++i)
    clear_entry(fd_table[i]);
  fd_table[0].kind = FdKind::NULL_IN;
  fd_table[0].readable = true;
  fd_table[0].flags = O_RDONLY_V;
  fd_table[1].kind = FdKind::DEBUG_OUT;
  fd_table[1].writable = true;
  fd_table[1].flags = O_WRONLY_V;
  fd_table[2].kind = FdKind::DEBUG_OUT;
  fd_table[2].writable = true;
  fd_table[2].flags = O_WRONLY_V;

  heap_free(cwd_utf8);
  cwd_utf8 = nullptr;
  heap_free(root_utf8);
  root_utf8 = nullptr;
  if (module_path_utf8 != nullptr && module_path_utf8[0] != '\0') {
    const char *slash = nullptr;
    for (const char *p = module_path_utf8; *p != '\0'; ++p)
      if (*p == '\\' || *p == '/')
        slash = p;
    if (slash != nullptr && slash != module_path_utf8) {
      size_t len = static_cast<size_t>(slash - module_path_utf8);
      auto *dir = static_cast<char *>(heap_alloc(len + 1));
      if (dir != nullptr) {
        inline_memcpy(dir, module_path_utf8, len);
        dir[len] = '\0';
        int error = 0;
        cwd_utf8 = normalise_absolute(dir, &error);
        heap_free(dir);
      }
    }
  }
  if (cwd_utf8 == nullptr)
    cwd_utf8 = str_dup("/");
}

void fd_fini() {
  for (int i = 0; i < MAX_FDS; ++i)
    if (fd_table[i].kind != FdKind::FREE)
      release_slot(i);
  sweep_pending_deletes(true);
}

int fifo_open_resolved(const char *resolved, int flags, int *error);

namespace {

// Open an already-resolved path with POSIX flags.  Takes
// ownership of `resolved` only on success.
// native_access: verbatim CreateFileW desired-access mask when
// != ~0u (__wince_open_ex access_mode); native_flags: FILE_FLAG_*
// bits ORed into the CreateFileW flags; backup_semantics:
// FILE_FLAG_BACKUP_SEMANTICS (directory open with any access).
ErrorOr<int> open_resolved(char *resolved, int flags,
                           int share_mode = -1, uint32_t attributes = 0,
                           uint32_t native_access = ~uint32_t(0),
                           uint32_t native_flags = 0,
                           bool backup_semantics = false) {
  // Link markers: follow unless O_NOFOLLOW.  Depth-guarded.
  {
    char target[1024];
    int kind = link_read_resolved(resolved, target, sizeof(target));
    if (kind != 0 && (flags & O_NOFOLLOW_V) == 0) {
      if ((flags & O_CREAT_V) != 0 && (flags & O_EXCL_V) != 0)
        return Error(EEXIST);
      static thread_local int link_depth = 0;
      if (link_depth >= 8)
        return Error(ELOOP);
      int error = 0;
      char *next = link_target_resolved(resolved, target, &error);
      if (next == nullptr)
        return Error(error);
      ++link_depth;
      auto result = open_resolved(next, flags, share_mode, attributes,
                                  native_access, native_flags,
                                  backup_semantics);
      --link_depth;
      if (result.has_value())
        heap_free(resolved);
      else
        heap_free(next);
      return result;
    }
  }
  // Synthesised devices: std's sanitize_standard_fds and
  // Stdio::null open /dev/null O_RDWR, and there is no such
  // device file on the volume.  /dev/full, /dev/urandom,
  // /dev/random and /dev/tty (debug output sink / EOF source,
  // there is no terminal) follow the same pattern; the stored
  // path distinguishes them in fd_read/fd_write.  Takes
  // ownership of `resolved` only on success, like the rest.
  static const char *const dev_names[] = {"/dev/null", "/dev/zero",
                                          "/dev/full", "/dev/urandom",
                                          "/dev/random", "/dev/tty"};
  for (const char *dev : dev_names) {
    if (!is_special_path(resolved, dev))
      continue;
    if ((flags & O_DIRECTORY_V) != 0)
      return Error(ENOTDIR);
    int fd = alloc_fd();
    if (fd < 0)
      return Error(EMFILE);
    FdEntry &e = fd_table[fd];
    clear_entry(e);
    e.kind = FdKind::NULL_DEV;
    e.path = resolved;
    e.flags = flags;
    e.nonblock = (flags & O_NONBLOCK_V) != 0;
    e.readable = (flags & O_ACCMODE_V) != O_WRONLY_V;
    e.writable = (flags & O_ACCMODE_V) != O_RDONLY_V;
    return fd;
  }
  // /dev/stdin|stdout|stderr, /dev/fd/N, /proc/self/fd/N: dup of
  // the named fd (the usual Linux meaning).  /proc/self/exe and
  // /dev/ptmx and /dev/pts/N are handled below / by ext.
  {
    int named = -1;
    if (is_special_path(resolved, "/dev/stdin"))
      named = 0;
    else if (is_special_path(resolved, "/dev/stdout"))
      named = 1;
    else if (is_special_path(resolved, "/dev/stderr"))
      named = 2;
    else {
      const char *rest = nullptr;
      char *visible = visible_path_dup(resolved);
      if (visible != nullptr) {
        if (str_len(visible) > 8) {
          bool devfd = true;
          const char *pre = "/dev/fd/";
          for (int i = 0; i < 8; ++i)
            if (visible[i] != pre[i])
              devfd = false;
          if (devfd)
            rest = visible + 8;
        }
        if (rest == nullptr && str_len(visible) > 14) {
          bool procfd = true;
          const char *pre = "/proc/self/fd/";
          for (int i = 0; i < 14; ++i)
            if (visible[i] != pre[i])
              procfd = false;
          if (procfd)
            rest = visible + 14;
        }
        if (rest != nullptr && rest[0] != '\0') {
          int value = 0;
          bool digits = true;
          for (const char *q = rest; *q != '\0'; ++q) {
            if (*q < '0' || *q > '9') {
              digits = false;
              break;
            }
            value = value * 10 + (*q - '0');
            if (value >= MAX_FDS)
              digits = false;
          }
          if (digits)
            named = value;
        }
        heap_free(visible);
      }
    }
    if (named >= 0) {
      if (!fd_is_open(named))
        return Error(ENOENT);
      auto duped = fd_dup(named, 0, -1);
      if (duped.has_value())
        heap_free(resolved);
      return duped;
    }
  }
  // Extension specials (/dev/ptmx, /dev/pts/N): ext.cpp decides.
  if (__wince_ext_open_special != nullptr) {
    int ext_error = 0;
    int ext_fd = __wince_ext_open_special(resolved, flags, &ext_error);
    if (ext_fd >= 0) {
      heap_free(resolved);
      return ext_fd;
    }
    if (ext_fd == -1)
      return Error(ext_error != 0 ? ext_error : EIO);
    // -2: not an ext special, fall through.
  }
  // mkfifo rendezvous marker: open pairs with the other side
  // over loopback TCP (see fifo_open_resolved below).
  if (marker_kind(resolved) == 1) {
    int fifo_error = 0;
    int fifo_fd = fifo_open_resolved(resolved, flags, &fifo_error);
    if (fifo_fd < 0)
      return Error(fifo_error != 0 ? fifo_error : EIO);
    heap_free(resolved);
    return fifo_fd;
  }
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return Error(error);
  DWORD attrs = ::GetFileAttributesW(wide);
  bool exists = attrs != INVALID_FILE_ATTRIBUTES;
  bool is_dir = exists && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
  if (str_eq(resolved, "/")) {
    exists = true;
    is_dir = true;
  }

  if (is_dir) {
    heap_free(wide);
    if (((flags & O_ACCMODE_V) != O_RDONLY_V && !backup_semantics) ||
        (flags & O_TRUNC_V) != 0)
      return Error(EISDIR);
    if ((flags & (O_CREAT_V | O_EXCL_V)) == (O_CREAT_V | O_EXCL_V))
      return Error(EEXIST);
    auto fd = open_dir_fd(resolved);
    if (fd.has_value()) {
      fd_table[fd.value()].flags = flags;
      fd_table[fd.value()].nonblock = (flags & O_NONBLOCK_V) != 0;
      heap_free(resolved);
    }
    return fd;
  }
  if ((flags & O_DIRECTORY_V) != 0) {
    heap_free(wide);
    return Error(exists ? ENOTDIR : ENOENT);
  }

  DWORD access = 0;
  if (native_access != ~uint32_t(0))
    access = native_access;
  else switch (flags & O_ACCMODE_V) {
  case O_RDONLY_V:
    access = GENERIC_READ;
    break;
  case O_WRONLY_V:
    access = GENERIC_WRITE;
    break;
  default:
    access = GENERIC_READ | GENERIC_WRITE;
    break;
  }
  DWORD disposition;
  if ((flags & O_CREAT_V) != 0)
    disposition = (flags & O_EXCL_V) != 0   ? CREATE_NEW
                  : (flags & O_TRUNC_V) != 0 ? CREATE_ALWAYS
                                             : OPEN_ALWAYS;
  else
    disposition = (flags & O_TRUNC_V) != 0 ? TRUNCATE_EXISTING : OPEN_EXISTING;

  // Native share mode / creation attributes (__wince_open).  The
  // POSIX form passes share_mode=-1 / attributes=0 and gets the
  // historical FILE_SHARE_RW + FILE_ATTRIBUTE_NORMAL.  Only the
  // regular-file CreateFileW below can honour them; synthesised
  // devices, directories, fifo markers and link targets have no
  // native sharing object, so the values are validated by the
  // caller and then have no effect there (stated contract, not a
  // silent drop of an unknown bit).
  DWORD share = share_mode < 0 ? FILE_SHARE_RW
                               : static_cast<DWORD>(share_mode);
  DWORD create_attrs = attributes != 0 ? static_cast<DWORD>(attributes)
                                       : FILE_ATTRIBUTE_NORMAL;
  create_attrs |= native_flags; // FILE_FLAG_* (__wince_open_ex)
  HANDLE handle = ::CreateFileW(wide, access, share, nullptr, disposition,
                                create_attrs, nullptr);
  heap_free(wide);
  if (handle == INVALID_HANDLE_VALUE)
    return Error(last_errno());
  int fd = alloc_fd();
  if (fd < 0) {
    ::CloseHandle(handle);
    return Error(EMFILE);
  }
  FdEntry &e = fd_table[fd];
  clear_entry(e);
  e.kind = FdKind::FILE;
  e.handle = handle;
  e.path = resolved;
  e.flags = flags;
  e.nonblock = (flags & O_NONBLOCK_V) != 0;
  e.append = (flags & O_APPEND_V) != 0;
  e.readable = (flags & O_ACCMODE_V) != O_WRONLY_V;
  e.writable = (flags & O_ACCMODE_V) != O_RDONLY_V;
  if (e.append)
    ::SetFilePointer(handle, 0, nullptr, FILE_END);
  return fd;
}

} // namespace

ErrorOr<int> fd_open_flags(int dirfd, const char *path, int flags) {
  int error = 0;
  char *resolved = resolve_at(dirfd, path, &error);
  if (resolved == nullptr)
    return Error(error);
  if (__wince_posix2_path_check != nullptr) {
    // Landlock rules + fanotify permission events (posix2_security.cpp).
    int write_access =
        (flags & O_ACCMODE_V) != O_RDONLY_V || (flags & O_CREAT_V) != 0 ||
        (flags & O_TRUNC_V) != 0;
    int denied = __wince_posix2_path_check(resolved, write_access);
    if (denied != 0) {
      heap_free(resolved);
      return Error(denied);
    }
  }
  auto fd = open_resolved(resolved, flags);
  if (!fd.has_value())
    heap_free(resolved);
  return fd;
}

ErrorOr<int> fd_open(const char *path, OpenAccess access,
                     OpenDisposition disposition, bool append) {
  int flags = access == OpenAccess::READ    ? O_RDONLY_V
              : access == OpenAccess::WRITE ? O_WRONLY_V
                                            : O_RDWR_V;
  switch (disposition) {
  case OpenDisposition::EXISTING:
    break;
  case OpenDisposition::CREATE_TRUNCATE:
    flags |= O_CREAT_V | O_TRUNC_V;
    break;
  case OpenDisposition::CREATE_APPEND:
    flags |= O_CREAT_V | O_APPEND_V;
    break;
  case OpenDisposition::CREATE_EXCLUSIVE:
    flags |= O_CREAT_V | O_EXCL_V;
    break;
  }
  if (append)
    flags |= O_APPEND_V;
  return fd_open_flags(AT_FDCWD_VALUE, path, flags);
}


// User-buffer validation for read/write: WinCE does not turn a bad
// buffer into an error return -- ReadFile/WriteFile on an unmapped
// address faults and wedges the process in an OS dialog.  Walk the
// range with VirtualQuery and report EFAULT like POSIX instead.
bool buffer_accessible(const void *buf, size_t count, bool writable) {
  if (count == 0)
    return true;
  uintptr_t addr = reinterpret_cast<uintptr_t>(buf);
  if (addr == 0 || addr + count < addr)
    return false;
  uintptr_t end = addr + count;
  while (addr < end) {
    MEMORY_BASIC_INFORMATION info;
    if (::VirtualQuery(reinterpret_cast<const void *>(addr), &info,
                       sizeof(info)) == 0)
      return false;
    if (info.state != MEM_COMMIT || info.protect == PAGE_NOACCESS)
      return false;
    if (writable && info.protect != PAGE_READWRITE &&
        info.protect != PAGE_EXECUTE_READWRITE && info.protect != 0x08u &&
        info.protect != 0x80u)
      return false;
    uintptr_t region_end =
        reinterpret_cast<uintptr_t>(info.base_address) + info.region_size;
    if (region_end <= addr)
      return false;
    addr = region_end;
  }
  return true;
}

IoResult fd_read(int fd, void *buf, size_t count) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FdKind::FREE ||
      !fd_table[fd].readable)
    return {0, EBADF};
  if (!buffer_accessible(buf, count, /*writable=*/true))
    return {0, EFAULT};
  FdEntry &e = fd_table[fd];
  if (e.kind == FdKind::SOCKET && e.shutdown_rd)
    return {0, 0}; // EOF after shutdown(SHUT_RD)
  if (e.kind == FdKind::NULL_IN)
    return {0, 0}; // EOF
  if (e.kind == FdKind::NULL_DEV) {
    const char *path = e.path != nullptr ? e.path : "";
    if (is_special_path(path, "/dev/zero")) {
      auto *bytes = static_cast<unsigned char *>(buf);
      for (size_t i = 0; i < count; ++i)
        bytes[i] = 0;
      return {count, 0};
    }
    if (is_special_path(path, "/dev/urandom") ||
        is_special_path(path, "/dev/random")) {
      // Device CSPRNG (rand_s), 4 bytes per call.
      auto *bytes = static_cast<unsigned char *>(buf);
      size_t done = 0;
      while (done < count) {
        unsigned int value = 0;
        if (::rand_s(&value) != 0)
          return done > 0 ? IoResult{done, 0} : IoResult{0, EIO};
        for (int i = 0; i < 4 && done < count; ++i)
          bytes[done++] =
              static_cast<unsigned char>((value >> (8 * i)) & 0xff);
      }
      return {done, 0};
    }
    return {0, 0}; // /dev/null, /dev/full, /dev/tty: EOF
  }
  if (e.kind == FdKind::EXT) {
    if (__wince_ext_read == nullptr)
      return {0, EBADF};
    int error = 0;
    int64_t n = __wince_ext_read(e.sock, buf, count, e.nonblock ? 1 : 0,
                                   &error);
    if (n < 0)
      return {0, error != 0 ? error : EIO};
    return {static_cast<size_t>(n), 0};
  }
  if (e.kind == FdKind::DIR)
    return {0, EISDIR};
  if (e.kind == FdKind::VIRTUAL_CONSOLE) {
    if (__wince_console_read == nullptr)
      return {0, EBADF};
    int error = 0;
    int64_t n = __wince_console_read(e.sock, buf, count,
                                     e.nonblock ? 1 : 0, &error);
    if (n < 0)
      return {0, error != 0 ? error : EIO};
    return {static_cast<size_t>(n), 0};
  }
  if (e.kind == FdKind::PIPE_FILE) {
    // Tail the read-side file; EOF when the peer closes its
    // write end (the matching .eof marker).  Blocking semantics
    // by polling, as there is no waitable object for file
    // growth here.
    for (;;) {
      ::SetFilePointer(e.pipe_in, static_cast<int32_t>(e.pipe_offset),
                       nullptr, FILE_BEGIN);
      DWORD got = 0;
      if (!::ReadFile(e.pipe_in, buf, static_cast<DWORD>(count), &got,
                      nullptr))
        return {0, last_errno()};
      if (got > 0) {
        e.pipe_offset += got;
        return {got, 0};
      }
      if (e.path != nullptr &&
          pipe_marker_exists(e.path,
                             e.pipe_reversed ? ".out.eof" : ".in.eof"))
        return {0, 0}; // EOF
      if (e.nonblock)
        return {0, EAGAIN};
      ::Sleep(25);
    }
  }
  if (e.kind == FdKind::SOCKET) {
    if (__wince_socket_read == nullptr)
      return {0, EBADF};
    int error = 0;
    int64_t n = __wince_socket_read(e.sock, buf, count, &error);
    if (n < 0)
      return {0, error != 0 ? error : EIO};
    return {static_cast<size_t>(n), 0};
  }
  if (e.kind != FdKind::FILE)
    return {0, EBADF};
  size_t done = 0;
  while (done < count) {
    DWORD chunk = static_cast<DWORD>(
        (count - done) > 0x40000000u ? 0x40000000u : (count - done));
    DWORD got = 0;
    if (!::ReadFile(e.handle, static_cast<char *>(buf) + done, chunk, &got,
                    nullptr)) {
      if (done > 0)
        break;
      return {0, last_errno()};
    }
    if (got == 0)
      break; // EOF
    done += got;
  }
  if (__wince_partial_note_io != nullptr && done > 0)
    __wince_partial_note_io(done, 0);
  return {done, 0};
}

IoResult fd_write(int fd, const void *buf, size_t count) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FdKind::FREE)
    return {0, EBADF};
  FdEntry &e = fd_table[fd];
  if (e.kind == FdKind::DIR)
    return {0, EISDIR};
  if (!e.writable)
    return {0, EBADF};
  if (!buffer_accessible(buf, count, /*writable=*/false))
    return {0, EFAULT};
  if (e.kind == FdKind::PIPE_FILE) {
    // Append to <base>.out synchronously; the parent proxy
    // tails it into the pipe socket.
    ::SetFilePointer(e.handle, 0, nullptr, FILE_END);
    size_t done = 0;
    while (done < count) {
      DWORD put = 0;
      if (!::WriteFile(e.handle, static_cast<const char *>(buf) + done,
                       static_cast<DWORD>(count - done), &put,
                       nullptr)) {
        if (done > 0)
          break;
        return {0, last_errno()};
      }
      if (put == 0)
        return done > 0 ? IoResult{done, 0} : IoResult{0, ENOSPC};
      done += put;
    }
    return {done, 0};
  }
  if (e.kind == FdKind::SOCKET && e.shutdown_wr)
    return {0, EPIPE};
  if (e.kind == FdKind::SOCKET) {
    if (__wince_socket_write == nullptr)
      return {0, EBADF};
    int error = 0;
    int64_t n = __wince_socket_write(e.sock, buf, count, &error);
    if (n < 0)
      return {0, error != 0 ? error : EIO};
    return {static_cast<size_t>(n), 0};
  }
  if (e.kind == FdKind::EXT) {
    if (__wince_ext_write == nullptr)
      return {0, EBADF};
    int error = 0;
    int64_t n = __wince_ext_write(e.sock, buf, count,
                                    e.nonblock ? 1 : 0, &error);
    if (n < 0)
      return {0, error != 0 ? error : EIO};
    return {static_cast<size_t>(n), 0};
  }
  if (e.kind == FdKind::NULL_DEV) {
    if (e.path != nullptr && is_special_path(e.path, "/dev/full"))
      return {0, ENOSPC};
    if (e.path != nullptr && is_special_path(e.path, "/dev/tty")) {
      // No terminal: the debug-output sink is the closest thing.
      FdEntry saved = e;
      e.kind = FdKind::DEBUG_OUT;
      IoResult r = fd_write(fd, buf, count);
      fd_table[fd] = saved;
      return r;
    }
    return {count, 0}; // discard
  }
  if (e.kind == FdKind::VIRTUAL_CONSOLE) {
    if (__wince_console_write == nullptr)
      return {0, EBADF};
    int error = 0;
    int64_t n = __wince_console_write(e.sock, buf, count, &error);
    if (n < 0)
      return {0, error != 0 ? error : EIO};
    return {static_cast<size_t>(n), 0};
  }
  if (e.kind == FdKind::DEBUG_OUT) {
    const char *p = static_cast<const char *>(buf);
    size_t remaining = count;
    while (remaining > 0) {
      char chunk[256];
      size_t n = remaining < sizeof(chunk) - 1 ? remaining
                                               : sizeof(chunk) - 1;
      inline_memcpy(chunk, p, n);
      chunk[n] = '\0';
      size_t units = __wince_utf8_to_utf16_len(chunk);
      auto *wide =
          static_cast<WCHAR *>(heap_alloc((units + 1) * sizeof(WCHAR)));
      if (wide == nullptr)
        return {0, ENOMEM};
      __wince_utf8_to_utf16(wide, units + 1, chunk);
      ::OutputDebugStringW(wide);
      heap_free(wide);
      p += n;
      remaining -= n;
    }
    return {count, 0};
  }
  if (e.kind != FdKind::FILE)
    return {0, EBADF};
  if (__wince_partial_check_fsize != nullptr) {
    auto pos = fd_seek(fd, 0, e.append ? 2 : 1);
    if (pos.has_value()) {
      int limit_rc = __wince_partial_check_fsize(
          pos.value() + static_cast<int64_t>(count));
      if (limit_rc != 0)
        return {0, limit_rc};
    }
  }
  if (e.append)
    ::SetFilePointer(e.handle, 0, nullptr, FILE_END);
  size_t done = 0;
  while (done < count) {
    DWORD chunk = static_cast<DWORD>(
        (count - done) > 0x40000000u ? 0x40000000u : (count - done));
    DWORD put = 0;
    if (!::WriteFile(e.handle, static_cast<const char *>(buf) + done, chunk,
                     &put, nullptr)) {
      if (done > 0)
        break;
      return {0, last_errno()};
    }
    if (put == 0)
      return done > 0 ? IoResult{done, 0} : IoResult{0, ENOSPC};
    done += put;
  }
  if (__wince_partial_note_io != nullptr && done > 0)
    __wince_partial_note_io(done, 1);
  return {done, 0};
}

ErrorOr<int64_t> fd_seek(int fd, int64_t offset, int whence) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FdKind::FREE)
    return Error(EBADF);
  if (fd_table[fd].kind == FdKind::NULL_DEV)
    return int64_t(0);
  if (fd_table[fd].kind != FdKind::FILE)
    return Error(ESPIPE);
  DWORD method = FILE_BEGIN;
  if (whence == 1)
    method = FILE_CURRENT;
  else if (whence == 2)
    method = FILE_END;
  else if (whence != 0)
    return Error(EINVAL);
  // A negative resulting offset is EINVAL (POSIX); WinCE reports a
  // generic error, so check the target position first.
  {
    int64_t base = 0;
    if (whence == 1 && offset < 0) {
      int32_t hi = 0;
      DWORD lo = ::SetFilePointer(fd_table[fd].handle, 0, &hi,
                                  FILE_CURRENT);
      if (lo == INVALID_SET_FILE_POINTER && last_errno() != 0)
        return Error(last_errno());
      base = (static_cast<int64_t>(static_cast<uint32_t>(hi)) << 32) | lo;
    } else if (whence == 2 && offset < 0) {
      BY_HANDLE_FILE_INFORMATION info;
      if (!::GetFileInformationByHandle(fd_table[fd].handle, &info))
        return Error(last_errno());
      base = (static_cast<int64_t>(info.file_size_high) << 32) |
             info.file_size_low;
    }
    if (base + offset < 0)
      return Error(EINVAL);
  }
  int32_t low = static_cast<int32_t>(offset & 0xffffffff);
  int32_t high = static_cast<int32_t>(offset >> 32);
  DWORD result = ::SetFilePointer(fd_table[fd].handle, low, &high, method);
  if (result == INVALID_SET_FILE_POINTER) {
    int e = last_errno();
    if (e != 0)
      return Error(e);
  }
  return (static_cast<int64_t>(static_cast<uint32_t>(high)) << 32) | result;
}

namespace {

int positioned_fd_ok(int fd, bool for_write) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FdKind::FREE ||
      (for_write ? !fd_table[fd].writable : !fd_table[fd].readable))
    return EBADF;
  if (fd_table[fd].kind == FdKind::DIR)
    return EISDIR;
  if (fd_table[fd].kind != FdKind::FILE)
    return ESPIPE;
  return 0;
}

} // namespace

IoResult fd_pread(int fd, void *buf, size_t count, int64_t offset) {
  int rc = positioned_fd_ok(fd, false);
  if (rc != 0)
    return {0, rc};
  if (offset < 0)
    return {0, EINVAL};
  auto saved = fd_seek(fd, 0, 1);
  if (!saved.has_value())
    return {0, saved.error()};
  auto sought = fd_seek(fd, offset, 0);
  if (!sought.has_value())
    return {0, sought.error()};
  IoResult result = fd_read(fd, buf, count);
  fd_seek(fd, saved.value(), 0); // restore even on read error
  return result;
}

IoResult fd_pwrite(int fd, const void *buf, size_t count, int64_t offset) {
  int rc = positioned_fd_ok(fd, true);
  if (rc != 0)
    return {0, rc};
  if (offset < 0)
    return {0, EINVAL};
  if (fd_table[fd].append)
    return fd_write(fd, buf, count); // appends; offset ignored
  auto saved = fd_seek(fd, 0, 1);
  if (!saved.has_value())
    return {0, saved.error()};
  auto sought = fd_seek(fd, offset, 0);
  if (!sought.has_value())
    return {0, sought.error()};
  IoResult result = fd_write(fd, buf, count);
  fd_seek(fd, saved.value(), 0);
  return result;
}

int fd_close(int fd) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FdKind::FREE ||
      fd_table[fd].kind == FdKind::RESERVED)
    return EBADF;
  trace_event("fd-close", fd,
              static_cast<int32_t>(fd_table[fd].kind));
  return release_slot(fd);
}

bool fd_is_open(int fd) {
  return fd >= 0 && fd < MAX_FDS && fd_table[fd].kind != FdKind::FREE &&
         fd_table[fd].kind != FdKind::RESERVED;
}
bool fd_readable(int fd) {
  return fd_is_open(fd) && fd_table[fd].readable;
}
bool fd_writable(int fd) {
  return fd_is_open(fd) && fd_table[fd].writable;
}
FdKind fd_kind(int fd) {
  if (fd < 0 || fd >= MAX_FDS)
    return FdKind::FREE;
  return fd_table[fd].kind;
}
HANDLE fd_handle(int fd) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind != FdKind::FILE)
    return nullptr;
  return fd_table[fd].handle;
}
const char *fd_path(int fd) {
  if (fd < 0 || fd >= MAX_FDS)
    return nullptr;
  return fd_table[fd].path;
}
ErrorOr<int> fd_flags(int fd) {
  if (!fd_is_open(fd))
    return Error(EBADF);
  return fd_table[fd].flags;
}
bool fd_nonblock(int fd) {
  return fd_is_open(fd) && fd_table[fd].nonblock;
}

int fd_set_nonblock(int fd, bool nonblock) {
  if (!fd_is_open(fd))
    return EBADF;
  // File status flags are shared across dup'd slots.
  for (int i = 0; i < MAX_FDS; ++i) {
    if (fd_table[i].kind == FdKind::FREE)
      continue;
    if (i != fd && (fd_table[fd].refcount == nullptr ||
                    fd_table[i].refcount != fd_table[fd].refcount))
      continue;
    fd_table[i].nonblock = nonblock;
    if (nonblock)
      fd_table[i].flags |= O_NONBLOCK_V;
    else
      fd_table[i].flags &= ~O_NONBLOCK_V;
  }
  return 0;
}

ErrorOr<int> fd_dup(int oldfd, int minfd, int exactfd) {
  if (!fd_is_open(oldfd))
    return Error(EBADF);
  if (exactfd >= 0) {
    if (exactfd >= MAX_FDS)
      return Error(EBADF);
    if (exactfd == oldfd)
      return exactfd;
  }
  // A fresh description needs its refcount block before the
  // lock is taken (heap_alloc may block); if another thread
  // installed one meanwhile, ours is freed unused.
  int *fresh_rc = nullptr;
  if (fd_table[oldfd].refcount == nullptr) {
    fresh_rc = static_cast<int *>(heap_alloc(sizeof(int)));
    if (fresh_rc == nullptr)
      return Error(ENOMEM);
    *fresh_rc = 1;
  }
  lock_fd_table();
  if (!fd_is_open(oldfd)) {
    unlock_fd_table();
    heap_free(fresh_rc);
    return Error(EBADF);
  }
  int newfd = exactfd;
  if (newfd < 0) {
    for (int i = minfd < 0 ? 0 : minfd; i < MAX_FDS; ++i)
      if (fd_table[i].kind == FdKind::FREE) {
        newfd = i;
        break;
      }
    if (newfd < 0) {
      unlock_fd_table();
      heap_free(fresh_rc);
      return Error(EMFILE);
    }
  }
  if (fd_table[oldfd].refcount == nullptr) {
    fd_table[oldfd].refcount = fresh_rc;
    fresh_rc = nullptr;
  }
  // Detach any occupant of the target slot and install the
  // duplicate atomically: releasing the occupant first and
  // installing afterwards would let a concurrent alloc claim
  // the number in between.  The occupant is disposed of after
  // unlocking (dup2 closes the target description).
  bool has_occupant = fd_table[newfd].kind != FdKind::FREE &&
                      fd_table[newfd].kind != FdKind::RESERVED;
  FdEntry occupant = fd_table[newfd];
  fd_table[newfd] = fd_table[oldfd];
  refcount_inc(fd_table[newfd].refcount);
  unlock_fd_table();
  heap_free(fresh_rc);
  if (has_occupant)
    dispose_detached(newfd, occupant);
  trace_event("fd-dup", oldfd, newfd);
  return newfd;
}

int fd_setfl(int fd, int flags) {
  if (!fd_is_open(fd))
    return EBADF;
  bool nonblock = (flags & O_NONBLOCK_V) != 0;
  if (fd_table[fd].kind == FdKind::SOCKET &&
      __wince_socket_set_nonblock != nullptr) {
    int rc = __wince_socket_set_nonblock(fd_table[fd].sock, nonblock ? 1 : 0);
    if (rc != 0)
      return rc;
  }
  // O_APPEND is a description flag: update dup'd slots too.
  for (int i = 0; i < MAX_FDS; ++i) {
    if (fd_table[i].kind == FdKind::FREE)
      continue;
    if (i != fd && (fd_table[fd].refcount == nullptr ||
                    fd_table[i].refcount != fd_table[fd].refcount))
      continue;
    fd_table[i].append = (flags & O_APPEND_V) != 0;
    if (fd_table[i].append)
      fd_table[i].flags |= O_APPEND_V;
    else
      fd_table[i].flags &= ~O_APPEND_V;
  }
  return fd_set_nonblock(fd, nonblock);
}

int fd_record_lock(int fd, int type, int64_t start, int64_t len) {
  if (!fd_is_open(fd))
    return EBADF;
  if (fd_table[fd].path == nullptr ||
      (type != 0 && type != 1 && type != 2)) // F_RDLCK/F_WRLCK/F_UNLCK
    return EINVAL;
  if (type == 2) {
    partial_record_lock(fd_table[fd].path, 2, start, len, false);
    int64_t ustart = start;
    int64_t uend = len == 0 ? -1 : ustart + len;
    for (int i = 0; i < MAX_LOCKS; ++i) {
      RecLock &r = rec_locks[i];
      if (r.path == nullptr || !str_eq(r.path, fd_table[fd].path))
        continue;
      int64_t rend = r.len == 0 ? -1 : r.start + r.len;
      bool overlaps = (uend < 0 || r.start < uend) &&
                      (rend < 0 || ustart < rend);
      if (overlaps) {
        heap_free(r.path);
        r.path = nullptr;
      }
    }
    return 0;
  }
  {
    int cross = partial_record_lock(fd_table[fd].path, type, start, len,
                                    false);
    if (cross != 0)
      return cross;
  }
  for (int i = 0; i < MAX_LOCKS; ++i) {
    if (rec_locks[i].path != nullptr)
      continue;
    rec_locks[i].path = str_dup(fd_table[fd].path);
    if (rec_locks[i].path == nullptr)
      return ENOMEM;
    rec_locks[i].type = type;
    rec_locks[i].start = start;
    rec_locks[i].len = len;
    return 0;
  }
  return ENOLCK;
}

int fd_flock(int fd, int operation) {
  if (!fd_is_open(fd))
    return EBADF;
  int type = operation & (1 | 2 | 8); // LOCK_SH|LOCK_EX|LOCK_UN
  if (type != 1 && type != 2 && type != 8)
    return EINVAL;
  if (fd_table[fd].refcount == nullptr) {
    auto *rc = static_cast<int *>(heap_alloc(sizeof(int)));
    if (rc == nullptr)
      return ENOMEM;
    *rc = 1;
    fd_table[fd].refcount = rc;
  }
  void *desc = fd_table[fd].refcount;
  const char *path = fd_table[fd].path != nullptr ? fd_table[fd].path : "";
  // Cross-process advisory registry (partial_lock.cpp); the
  // process-local table above is retained only for cleanup
  // bookkeeping compatibility.
  return partial_flock(desc, path, operation);
}

int fd_lockf(int fd, int cmd, int64_t len) {
  if (!fd_is_open(fd))
    return EBADF;
  if (cmd < 0 || cmd > 3)
    return EINVAL;
  if (fd_table[fd].path == nullptr)
    return EINVAL;
  auto pos = fd_seek(fd, 0, 1 /* SEEK_CUR */);
  int64_t start = pos.has_value() ? pos.value() : 0;
  int64_t length = len;
  if (length < 0) {
    start += length;
    length = -length;
    if (start < 0)
      return EINVAL;
  }
  return partial_lockf(fd_table[fd].path, cmd, start, length);
}

ErrorOr<int> fd_alloc_socket(uintptr_t sock, bool nonblock) {
  int fd = alloc_fd();
  if (fd < 0)
    return Error(EMFILE);
  clear_entry(fd_table[fd]);
  fd_table[fd].kind = FdKind::SOCKET;
  fd_table[fd].sock = sock;
  fd_table[fd].flags = O_RDWR_V | (nonblock ? O_NONBLOCK_V : 0);
  fd_table[fd].nonblock = nonblock;
  fd_table[fd].readable = true;
  fd_table[fd].writable = true;
  return fd;
}

ErrorOr<int> fd_alloc_pipe_file(const char *base) {
  return fd_alloc_pipe_file_ex(base, false, true, true);
}

ErrorOr<int> fd_alloc_pipe_file_ex(const char *base, bool reversed,
                                   bool readable, bool writable) {
  int fd = alloc_fd();
  if (fd < 0)
    return Error(EMFILE);
  char in_path[MAX_PATH_UTF8], out_path[MAX_PATH_UTF8];
  // Read side first, write side second, whichever files those
  // are for this end's direction.
  if (!pipe_path_into(in_path, sizeof(in_path), base,
                      reversed ? ".out" : ".in") ||
      !pipe_path_into(out_path, sizeof(out_path), base,
                      reversed ? ".in" : ".out")) {
    release_reservation(fd);
    return Error(ENAMETOOLONG);
  }
  HANDLE in_handle = pipe_open_raw(in_path, GENERIC_READ);
  HANDLE out_handle = pipe_open_raw(out_path, GENERIC_WRITE);
  char *copy = str_dup(base);
  if (in_handle == INVALID_HANDLE_VALUE ||
      out_handle == INVALID_HANDLE_VALUE || copy == nullptr) {
    if (in_handle != INVALID_HANDLE_VALUE)
      ::CloseHandle(in_handle);
    if (out_handle != INVALID_HANDLE_VALUE)
      ::CloseHandle(out_handle);
    heap_free(copy);
    release_reservation(fd);
    return Error(EIO);
  }
  clear_entry(fd_table[fd]);
  fd_table[fd].kind = FdKind::PIPE_FILE;
  fd_table[fd].handle = out_handle;
  fd_table[fd].pipe_in = in_handle;
  fd_table[fd].pipe_offset = 0;
  fd_table[fd].pipe_reversed = reversed;
  fd_table[fd].path = copy;
  fd_table[fd].flags =
      readable && writable ? O_RDWR_V : writable ? O_WRONLY_V : O_RDONLY_V;
  fd_table[fd].readable = readable;
  fd_table[fd].writable = writable;
  return fd;
}

ErrorOr<int> fd_alloc_console(uintptr_t console_id) {
  int fd = alloc_fd();
  if (fd < 0)
    return Error(EMFILE);
  clear_entry(fd_table[fd]);
  fd_table[fd].kind = FdKind::VIRTUAL_CONSOLE;
  fd_table[fd].sock = console_id;
  fd_table[fd].flags = O_RDWR_V;
  fd_table[fd].readable = true;
  fd_table[fd].writable = true;
  return fd;
}

bool fd_pipe_ready(int fd, bool write) {
  if (!fd_is_open(fd) || fd_table[fd].kind != FdKind::PIPE_FILE)
    return false;
  if (write)
    return fd_table[fd].writable;
  if (!fd_table[fd].readable)
    return false;
  FdEntry &e = fd_table[fd];
  DWORD size = ::SetFilePointer(e.pipe_in, 0, nullptr, FILE_END);
  if (size != INVALID_SET_FILE_POINTER &&
      static_cast<int64_t>(size) > e.pipe_offset)
    return true;
  return e.path != nullptr &&
         pipe_marker_exists(e.path, e.pipe_reversed ? ".out.eof" : ".in.eof");
}

void fd_mark_pipe_unix(int fd) {
  if (fd_is_open(fd) && fd_table[fd].kind == FdKind::PIPE_FILE)
    fd_table[fd].pipe_unix = true;
}

bool fd_pipe_unix(int fd) {
  return fd_is_open(fd) && fd_table[fd].kind == FdKind::PIPE_FILE &&
         fd_table[fd].pipe_unix;
}

ErrorOr<uintptr_t> fd_socket(int fd) {
  if (!fd_is_open(fd))
    return Error(EBADF);
  if (fd_table[fd].kind != FdKind::SOCKET)
    return Error(ENOTSOCK);
  return fd_table[fd].sock;
}

ErrorOr<int> fd_alloc_ext(uintptr_t ext_id, int flags, bool readable,
                          bool writable, const char *path) {
  int fd = alloc_fd();
  if (fd < 0)
    return Error(EMFILE);
  char *copy = path != nullptr ? str_dup(path) : nullptr;
  if (path != nullptr && copy == nullptr) {
    release_reservation(fd);
    return Error(ENOMEM);
  }
  clear_entry(fd_table[fd]);
  fd_table[fd].kind = FdKind::EXT;
  fd_table[fd].sock = ext_id;
  fd_table[fd].path = copy;
  fd_table[fd].flags = flags;
  fd_table[fd].nonblock = (flags & O_NONBLOCK_V) != 0;
  fd_table[fd].readable = readable;
  fd_table[fd].writable = writable;
  return fd;
}

uintptr_t fd_console_id(int fd) {
  if (!fd_is_open(fd) || fd_table[fd].kind != FdKind::VIRTUAL_CONSOLE)
    return 0;
  return fd_table[fd].sock;
}

ErrorOr<uintptr_t> fd_ext_id(int fd) {
  if (!fd_is_open(fd))
    return Error(EBADF);
  if (fd_table[fd].kind != FdKind::EXT)
    return Error(EINVAL);
  return fd_table[fd].sock;
}

void fd_mark_shutdown(int fd, int how) {
  if (!fd_is_open(fd) || fd_table[fd].kind != FdKind::SOCKET)
    return;
  if (how == 0 || how == 2) // SHUT_RD / SHUT_RDWR
    fd_table[fd].shutdown_rd = true;
  if (how == 1 || how == 2) // SHUT_WR / SHUT_RDWR
    fd_table[fd].shutdown_wr = true;
}

bool fd_shutdown_rd(int fd) {
  return fd_is_open(fd) && fd_table[fd].kind == FdKind::SOCKET &&
         fd_table[fd].shutdown_rd;
}

bool fd_shutdown_wr(int fd) {
  return fd_is_open(fd) && fd_table[fd].kind == FdKind::SOCKET &&
         fd_table[fd].shutdown_wr;
}

ErrorOr<int> open_dir_fd(const char *resolved) {
  int fd = alloc_fd();
  if (fd < 0)
    return Error(EMFILE);
  char *copy = str_dup(resolved);
  if (copy == nullptr) {
    release_reservation(fd);
    return Error(ENOMEM);
  }
  clear_entry(fd_table[fd]);
  fd_table[fd].kind = FdKind::DIR;
  fd_table[fd].path = copy;
  fd_table[fd].flags = O_RDONLY_V | O_DIRECTORY_V;
  fd_table[fd].readable = true;
  return fd;
}

int detach_dir_fd(int fd, char **path_out) {
  if (!fd_is_open(fd))
    return EBADF;
  if (fd_table[fd].kind != FdKind::DIR)
    return ENOTDIR;
  if (fd_table[fd].refcount != nullptr && *fd_table[fd].refcount > 1) {
    *path_out = str_dup(fd_table[fd].path);
    if (*path_out == nullptr)
      return ENOMEM;
    refcount_dec(fd_table[fd].refcount);
    lock_fd_table();
    clear_entry(fd_table[fd]);
    unlock_fd_table();
    return 0;
  }
  *path_out = fd_table[fd].path;
  heap_free(fd_table[fd].refcount);
  lock_fd_table();
  clear_entry(fd_table[fd]);
  unlock_fd_table();
  return 0;
}

int unlink_resolved(const char *resolved) {
  {
    int link_rc = partial_link_before_unlink(resolved);
    if (link_rc == 1)
      return 0;
    if (link_rc < 0)
      return -link_rc;
  }
  sweep_pending_deletes(false);
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return error;
  DWORD attrs = ::GetFileAttributesW(wide);
  if (attrs == INVALID_FILE_ATTRIBUTES) {
    int rc = last_errno();
    heap_free(wide);
    return rc;
  }
  if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
    heap_free(wide);
    return EISDIR;
  }
  // POSIX unlink needs a writable directory, not a writable file.
  if ((attrs & FILE_ATTRIBUTE_READONLY) != 0)
    ::SetFileAttributesW(wide, attrs & ~FILE_ATTRIBUTE_READONLY);

  auto *handles =
      static_cast<HANDLE *>(heap_alloc(MAX_FDS * sizeof(HANDLE)));
  size_t handle_count =
      handles != nullptr ? collect_open_handles(resolved, handles, MAX_FDS)
                         : 0;
  if (handle_count > 0) {
    // Held open by us: rename to trash, delete on last close.
    char *trash = nullptr;
    DWORD err = 0;
    heap_free(wide);
    if (move_to_trash(resolved, &trash, &err)) {
      if (!register_pending_delete(trash, handles, handle_count))
        heap_free(trash);
      heap_free(handles);
      return 0;
    }
    wide = resolved_to_utf16(resolved, &error);
    if (wide == nullptr) {
      heap_free(handles);
      return error;
    }
  }

  DWORD err = 0;
  if (delete_wide_retry(wide, &err)) {
    heap_free(wide);
    heap_free(handles);
    return 0;
  }
  heap_free(wide);
  if (is_sharing_error(err)) {
    // Nobody here holds it, yet the FSD counts it busy: the name
    // still goes away now, deletion is deferred to sweeps.
    char *trash = nullptr;
    DWORD trash_err = 0;
    if (move_to_trash(resolved, &trash, &trash_err)) {
      if (!register_pending_delete(trash, nullptr, 0))
        heap_free(trash);
      sweep_pending_deletes(false);
      heap_free(handles);
      return 0;
    }
  }
  heap_free(handles);
  return errno_from_win32(err);
}

int move_file_resolved(const char *old_resolved, const char *new_resolved) {
  int error = 0;
  WCHAR *wide_old = resolved_to_utf16(old_resolved, &error);
  WCHAR *wide_new =
      wide_old != nullptr ? resolved_to_utf16(new_resolved, &error) : nullptr;
  if (wide_old == nullptr || wide_new == nullptr) {
    heap_free(wide_old);
    heap_free(wide_new);
    return error;
  }
  static const DWORD backoff_ms[] = {5, 10, 20, 40, 80, 160, 320, 640};
  DWORD err = 0;
  bool ok = false;
  for (size_t i = 0;; ++i) {
    if (::MoveFileW(wide_old, wide_new)) {
      ok = true;
      break;
    }
    err = ::GetLastError();
    if (!is_sharing_error(err) ||
        i >= sizeof(backoff_ms) / sizeof(backoff_ms[0]))
      break;
    ::Sleep(backoff_ms[i]);
  }
  heap_free(wide_old);
  heap_free(wide_new);
  if (!ok)
    return errno_from_win32(err);
  retarget_fd_paths(old_resolved, new_resolved);
  return 0;
}

int remove_path(const char *path) {
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return error;
  int rc = unlink_resolved(resolved);
  if (rc == EISDIR) {
    // Empty directory: RemoveDirectoryW with the FSD-busy backoff.
    WCHAR *wide = resolved_to_utf16(resolved, &error);
    if (wide == nullptr) {
      heap_free(resolved);
      return error;
    }
    static const DWORD backoff_ms[] = {5, 10, 20, 40, 80, 160, 320, 640};
    rc = EIO;
    for (size_t i = 0;; ++i) {
      if (::RemoveDirectoryW(wide)) {
        rc = 0;
        break;
      }
      DWORD err = ::GetLastError();
      if (!is_sharing_error(err) ||
          i >= sizeof(backoff_ms) / sizeof(backoff_ms[0])) {
        rc = errno_from_win32(err);
        break;
      }
      ::Sleep(backoff_ms[i]);
    }
    heap_free(wide);
  }
  heap_free(resolved);
  return rc;
}

namespace {

int rename_resolved(const char *resolved_old, const char *resolved_new) {
  int error = 0;
  WCHAR *wide_old = resolved_to_utf16(resolved_old, &error);
  WCHAR *wide_new =
      wide_old != nullptr ? resolved_to_utf16(resolved_new, &error) : nullptr;
  if (wide_old == nullptr || wide_new == nullptr) {
    heap_free(wide_old);
    heap_free(wide_new);
    return error;
  }
  bool same = path_equal_ci(resolved_old, resolved_new);
  DWORD old_attrs = ::GetFileAttributesW(wide_old);
  DWORD old_err = ::GetLastError();
  DWORD new_attrs = ::GetFileAttributesW(wide_new);
  bool old_is_file = old_attrs != INVALID_FILE_ATTRIBUTES &&
                     (old_attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
  bool new_is_file = new_attrs != INVALID_FILE_ATTRIBUTES &&
                     (new_attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
  heap_free(wide_old);
  heap_free(wide_new);

  if (!same)
    partial_link_before_rename(resolved_old, resolved_new);
  if (same) {
    // Renaming onto itself succeeds (and must not delete it).
    if (old_attrs != INVALID_FILE_ATTRIBUTES)
      return 0;
    return errno_from_win32(old_err);
  }
  if (old_is_file && new_is_file) {
    // Replace: unlink the destination BEFORE any MoveFileW
    // attempt (a failed first MoveFileW poisons the retry on
    // device).  A missing source never reaches here, so the
    // destination survives a doomed rename.
    int rc = unlink_resolved(resolved_new);
    if (rc != 0)
      return rc;
  }
  return move_file_resolved(resolved_old, resolved_new);
}

} // namespace

int rename_path(const char *old_path, const char *new_path) {
  return rename_at(AT_FDCWD_VALUE, old_path, AT_FDCWD_VALUE, new_path);
}

int rename_at(int olddirfd, const char *old_path, int newdirfd,
              const char *new_path) {
  int error = 0;
  char *resolved_old = resolve_at(olddirfd, old_path, &error);
  if (resolved_old == nullptr)
    return error;
  char *resolved_new = resolve_at(newdirfd, new_path, &error);
  if (resolved_new == nullptr) {
    heap_free(resolved_old);
    return error;
  }
  int rc = rename_resolved(resolved_old, resolved_new);
  heap_free(resolved_old);
  heap_free(resolved_new);
  return rc;
}

int stdio_set_file(int fd, const char *path_utf8, int mode) {
  if (fd < 0 || fd > 2)
    return EBADF;
  int flags = mode == 0   ? O_RDONLY_V
              : mode == 2 ? (O_WRONLY_V | O_CREAT_V | O_APPEND_V)
                          : (O_WRONLY_V | O_CREAT_V | O_TRUNC_V);
  auto scratch = fd_open_flags(AT_FDCWD_VALUE, path_utf8, flags);
  if (!scratch.has_value())
    return scratch.error();
  if (scratch.value() != fd) {
    auto duped = fd_dup(scratch.value(), 0, fd);
    fd_close(scratch.value());
    if (!duped.has_value())
      return duped.error();
  }
  return 0;
}

int access_at(int dirfd, const char *path, int mode) {
  int error = 0;
  char *resolved = resolve_at(dirfd, path, &error);
  if (resolved == nullptr)
    return error;
  if (str_eq(resolved, "/") || is_special_path(resolved, "/dev/null") ||
      is_special_path(resolved, "/dev/zero") ||
      is_special_path(resolved, "/dev/full") ||
      is_special_path(resolved, "/dev/urandom") ||
      is_special_path(resolved, "/dev/random") ||
      is_special_path(resolved, "/dev/tty") ||
      is_special_path(resolved, "/dev/stdin") ||
      is_special_path(resolved, "/dev/stdout") ||
      is_special_path(resolved, "/dev/stderr") ||
      is_special_path(resolved, "/proc/self/exe")) {
    heap_free(resolved);
    return 0;
  }
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  heap_free(resolved);
  if (wide == nullptr)
    return error;
  DWORD attrs = ::GetFileAttributesW(wide);
  heap_free(wide);
  if (attrs == INVALID_FILE_ATTRIBUTES)
    return last_errno();
  if ((mode & 2) != 0 && (attrs & FILE_ATTRIBUTE_READONLY) != 0 &&
      (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0)
    return EACCES; // W_OK on a read-only file
  return 0;
}

ErrorOr<int> fd_open_debug() {
  int fd = alloc_fd();
  if (fd < 0)
    return Error(EMFILE);
  FdEntry &e = fd_table[fd];
  clear_entry(e);
  e.kind = FdKind::DEBUG_OUT;
  e.flags = O_WRONLY_V;
  e.writable = true;
  return fd;
}


// --- mkfifo / marker files -------------------------------------------
// A fifo is a marker file (".wince-fifo 1" header) plus a loopback
// TCP rendezvous: the first opener (reader or writer) listens on
// an ephemeral loopback port, records port+role in the marker
// under a named mutex, and a proxy thread splices the accepted
// connection to the socketpair end the opener holds.  The second
// opener reads the marker and connects.  This works across
// processes (the marker is the rendezvous), gives blocking
// RDONLY/WRONLY opens, O_RDONLY|O_NONBLOCK immediate success,
// O_WRONLY|O_NONBLOCK ENXIO with no reader, and O_RDWR immediate
// success (a self-pair).  Limits: with several readers, a writer
// pairs with the one registered waiter; extra nonblocking readers
// get a pair end that never receives (documented, not hidden).
// AF_UNIX bind uses the same marker idea (".wince-unix 1") from
// socket.cpp; marker_kind lets stat report S_IFIFO/S_IFSOCK in
// any process.

namespace {

struct Ws2Mini {
  int (*startup)(uint16_t, void *);
  uintptr_t (*socket)(int, int, int);
  int (*bind)(uintptr_t, const void *, int);
  int (*listen)(uintptr_t, int);
  uintptr_t (*accept)(uintptr_t, void *, int *);
  int (*connect)(uintptr_t, const void *, int);
  int (*send)(uintptr_t, const char *, int, int);
  int (*recv)(uintptr_t, char *, int, int);
  int (*closesocket)(uintptr_t);
  int (*getsockname)(uintptr_t, void *, int *);
  int (*shutdown)(uintptr_t, int);
  int (*select)(int, WINCE_FD_SET *, WINCE_FD_SET *, WINCE_FD_SET *,
                const WINCE_TIMEVAL *);
  int (*ioctlsocket)(uintptr_t, long, unsigned long *);
};

Ws2Mini *resolve_ws2_mini() {
  static Ws2Mini ws2;
  static volatile int32_t state = 0;
  if (state == 2)
    return &ws2;
  if (state == 3)
    return nullptr;
  if (::InterlockedCompareExchange(&state, 1, 0) != 0) {
    while (state == 1)
      ::Sleep(0);
    return state == 2 ? &ws2 : nullptr;
  }
  static const WCHAR ws2_name[] = {'w', 's', '2', '.', 'd', 'l', 'l', 0};
  HANDLE module = ::LoadLibraryW(ws2_name);
  bool ok = module != nullptr;
  if (ok) {
    auto sym = [module](const char *name) {
      return ::GetProcAddressA(module, name);
    };
    ws2.startup = reinterpret_cast<decltype(ws2.startup)>(sym("WSAStartup"));
    ws2.socket = reinterpret_cast<decltype(ws2.socket)>(sym("socket"));
    ws2.bind = reinterpret_cast<decltype(ws2.bind)>(sym("bind"));
    ws2.listen = reinterpret_cast<decltype(ws2.listen)>(sym("listen"));
    ws2.accept = reinterpret_cast<decltype(ws2.accept)>(sym("accept"));
    ws2.connect = reinterpret_cast<decltype(ws2.connect)>(sym("connect"));
    ws2.send = reinterpret_cast<decltype(ws2.send)>(sym("send"));
    ws2.recv = reinterpret_cast<decltype(ws2.recv)>(sym("recv"));
    ws2.closesocket =
        reinterpret_cast<decltype(ws2.closesocket)>(sym("closesocket"));
    ws2.getsockname =
        reinterpret_cast<decltype(ws2.getsockname)>(sym("getsockname"));
    ws2.shutdown = reinterpret_cast<decltype(ws2.shutdown)>(sym("shutdown"));
    ws2.select = reinterpret_cast<decltype(ws2.select)>(sym("select"));
    ws2.ioctlsocket =
        reinterpret_cast<decltype(ws2.ioctlsocket)>(sym("ioctlsocket"));
    ok = ws2.startup && ws2.socket && ws2.bind && ws2.listen && ws2.accept &&
         ws2.connect && ws2.send && ws2.recv && ws2.closesocket &&
         ws2.getsockname && ws2.shutdown && ws2.select && ws2.ioctlsocket;
  }
  if (ok) {
    static unsigned char wsadata[1024];
    ok = ws2.startup(0x0202, wsadata) == 0 || ws2.startup(0x0101, wsadata) == 0;
  }
  ::InterlockedExchange(&state, ok ? 2 : 3);
  return ok ? &ws2 : nullptr;
}

struct SockaddrInMini {
  int16_t family;
  uint16_t port; // network order
  uint32_t addr; // network order
  unsigned char zero[8];
};

SockaddrInMini loopback_mini(uint16_t port_host) {
  SockaddrInMini a{};
  a.family = 2; // AF_INET
  a.port = static_cast<uint16_t>((port_host << 8) | (port_host >> 8));
  a.addr = 0x0100007Fu; // 127.0.0.1
  return a;
}

// Loopback socketpair: returns 0 and two connected sockets.
int loopback_pair(Ws2Mini *ws2, uintptr_t *a_out, uintptr_t *b_out) {
  uintptr_t listener = ws2->socket(2, 1, 0);
  if (listener == ~uintptr_t(0))
    return EIO;
  SockaddrInMini addr = loopback_mini(0);
  if (ws2->bind(listener, &addr, sizeof(addr)) != 0 ||
      ws2->listen(listener, 1) != 0) {
    ws2->closesocket(listener);
    return EIO;
  }
  int len = sizeof(addr);
  if (ws2->getsockname(listener, &addr, &len) != 0) {
    ws2->closesocket(listener);
    return EIO;
  }
  uintptr_t b = ws2->socket(2, 1, 0);
  if (b == ~uintptr_t(0) || ws2->connect(b, &addr, sizeof(addr)) != 0) {
    if (b != ~uintptr_t(0))
      ws2->closesocket(b);
    ws2->closesocket(listener);
    return EIO;
  }
  uintptr_t a = ws2->accept(listener, nullptr, nullptr);
  ws2->closesocket(listener);
  if (a == ~uintptr_t(0)) {
    ws2->closesocket(b);
    return EIO;
  }
  *a_out = a;
  *b_out = b;
  return 0;
}

struct FifoHeld {
  uintptr_t returned = ~uintptr_t(0);
  uintptr_t held = ~uintptr_t(0);
  volatile int32_t connected = 0;
};
[[maybe_unused]] constexpr int MAX_FIFO_HELD = 64;
FifoHeld fifo_held[MAX_FIFO_HELD];

FifoHeld *fifo_held_register(uintptr_t returned, uintptr_t held) {
  for (int i = 0; i < MAX_FIFO_HELD; ++i) {
    if (fifo_held[i].returned == ~uintptr_t(0)) {
      fifo_held[i].returned = returned;
      fifo_held[i].held = held;
      fifo_held[i].connected = 0;
      return &fifo_held[i];
    }
  }
  return nullptr;
}

struct FifoProxy {
  Ws2Mini *ws2;
  uintptr_t listener;
  uintptr_t held;
  FifoHeld *slot;
};

bool fifo_send_all(Ws2Mini *ws2, uintptr_t sock, const char *buf, int len) {
  while (len > 0) {
    int n = ws2->send(sock, buf, len, 0);
    if (n <= 0)
      return false;
    buf += n;
    len -= n;
  }
  return true;
}

DWORD fifo_proxy_thread(void *param) {
  auto *proxy = static_cast<FifoProxy *>(param);
  Ws2Mini *ws2 = proxy->ws2;
  uintptr_t accepted = ws2->accept(proxy->listener, nullptr, nullptr);
  ws2->closesocket(proxy->listener);
  if (accepted == ~uintptr_t(0)) {
    if (proxy->slot != nullptr)
      proxy->slot->connected = -1;
    heap_free(proxy);
    return 0;
  }
  if (proxy->slot != nullptr)
    proxy->slot->connected = 1;
  // Splice accepted <-> held until either side ends.
  for (;;) {
    WINCE_FD_SET read_set;
    read_set.fd_count = 2;
    read_set.fd_array[0] = static_cast<WINCE_SOCKET>(accepted);
    read_set.fd_array[1] = static_cast<WINCE_SOCKET>(proxy->held);
    WINCE_TIMEVAL tv{1, 0};
    int rc = ws2->select(0, &read_set, nullptr, nullptr, &tv);
    if (rc < 0)
      break;
    if (rc == 0) {
      // Held end closed under us (fifo_partner_closed shuts it
      // down, which makes it readable; a timeout here just means
      // idle).  Keep waiting.
      continue;
    }
    bool done = false;
    for (unsigned i = 0; i < read_set.fd_count && !done; ++i) {
      uintptr_t src = read_set.fd_array[i];
      uintptr_t dst = src == accepted ? proxy->held : accepted;
      char buf[4096];
      int n = ws2->recv(src, buf, sizeof(buf), 0);
      if (n <= 0) {
        ws2->shutdown(dst, 1); // SHUT_WR: EOF to the other side
        done = true;
      } else if (!fifo_send_all(ws2, dst, buf, n)) {
        done = true;
      }
    }
    if (done)
      break;
  }
  ws2->closesocket(accepted);
  // The held end is closed by fifo_partner_closed when the
  // returned fd closes; if that already happened, held is the
  // invalid sentinel in the slot.
  if (proxy->slot != nullptr && proxy->slot->held != ~uintptr_t(0)) {
    ws2->closesocket(proxy->held);
    proxy->slot->held = ~uintptr_t(0);
  }
  heap_free(proxy);
  return 0;
}

uint32_t path_hash(const char *s) {
  uint32_t h = 2166136261u;
  for (const char *p = s; *p != '\0'; ++p) {
    unsigned char c = static_cast<unsigned char>(*p);
    if (c >= 'A' && c <= 'Z')
      c = static_cast<unsigned char>(c - 'A' + 'a');
    if (c == '\\')
      c = '/';
    h = (h ^ c) * 16777619u;
  }
  return h;
}

// Named-mutex guard for one marker file.  Best effort: if the
// mutex cannot be created the caller proceeds unlocked (the
// rendezvous still works in the common single-opener case).
struct MarkerLock {
  HANDLE handle = nullptr;
  explicit MarkerLock(const char *resolved) {
    WCHAR name[32];
    const char *prefix = "wince-mk-";
    size_t pos = 0;
    for (const char *p = prefix; *p != '\0'; ++p)
      name[pos++] = static_cast<WCHAR>(*p);
    uint32_t h = path_hash(resolved);
    for (int i = 7; i >= 0; --i) {
      int digit = static_cast<int>((h >> (4 * i)) & 0xf);
      name[pos++] = static_cast<WCHAR>(digit < 10 ? '0' + digit
                                                  : 'a' + digit - 10);
    }
    name[pos] = 0;
    handle = ::CreateMutexW(nullptr, 0, name);
    if (handle != nullptr)
      ::WaitForSingleObject(handle, 5000);
  }
  ~MarkerLock() {
    if (handle != nullptr) {
      ::ReleaseMutex(handle);
      ::CloseHandle(handle);
    }
  }
};

bool read_marker(const char *resolved, char *buf, size_t cap, size_t *len) {
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return false;
  HANDLE h = ::CreateFileW(wide, GENERIC_READ, FILE_SHARE_RW, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  heap_free(wide);
  if (h == INVALID_HANDLE_VALUE)
    return false;
  DWORD got = 0;
  BOOL ok = ::ReadFile(h, buf, static_cast<DWORD>(cap - 1), &got, nullptr);
  ::CloseHandle(h);
  if (!ok)
    return false;
  buf[got] = '\0';
  *len = got;
  return true;
}

bool write_marker(const char *resolved, const char *text, bool exclusive) {
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return false;
  HANDLE h = ::CreateFileW(wide, GENERIC_WRITE, FILE_SHARE_RW, nullptr,
                           exclusive ? CREATE_NEW : CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
  heap_free(wide);
  if (h == INVALID_HANDLE_VALUE)
    return false;
  DWORD put = 0;
  BOOL ok = ::WriteFile(h, text, static_cast<DWORD>(str_len(text)), &put,
                        nullptr);
  ::CloseHandle(h);
  return ok && put == str_len(text);
}

void format_marker(char *buf, size_t cap, const char *kind, int port,
                   int role) {
  // ".wince-<kind> 1\n<port> <role> <tick>\n" without printf.
  size_t pos = 0;
  auto append = [&](const char *s) {
    while (*s != '\0' && pos + 1 < cap)
      buf[pos++] = *s++;
  };
  auto append_uint = [&](uint32_t v) {
    char digits[12];
    int nd = 0;
    do {
      digits[nd++] = static_cast<char>('0' + v % 10);
      v /= 10;
    } while (v != 0);
    while (nd > 0 && pos + 1 < cap)
      buf[pos++] = digits[--nd];
  };
  append(".wince-");
  append(kind);
  append(" 1\n");
  append_uint(static_cast<uint32_t>(port));
  append(" ");
  append_uint(static_cast<uint32_t>(role));
  append(" ");
  append_uint(::GetTickCount());
  append("\n");
  buf[pos] = '\0';
}

bool parse_marker(const char *buf, const char *kind, int *port, int *role) {
  // First line ".wince-<kind> 1", second "<port> <role> ...".
  const char *p = buf;
  const char *prefix = ".wince-";
  for (int i = 0; prefix[i] != '\0'; ++i)
    if (p[i] != prefix[i])
      return false;
  p += 7;
  for (int i = 0; kind[i] != '\0'; ++i)
    if (p[i] != kind[i])
      return false;
  p += str_len(kind);
  if (p[0] != ' ' || p[1] != '1')
    return false;
  while (*p != '\0' && *p != '\n')
    ++p;
  if (*p == '\n')
    ++p;
  int values[2] = {0, 0};
  for (int v = 0; v < 2; ++v) {
    while (*p == ' ')
      ++p;
    if (*p < '0' || *p > '9')
      return v == 1; // port parsed, role optional
    int value = 0;
    while (*p >= '0' && *p <= '9')
      value = value * 10 + (*p++ - '0');
    values[v] = value;
  }
  *port = values[0];
  *role = values[1];
  return true;
}

int alloc_fifo_fd(uintptr_t sock, int flags) {
  bool nonblock = (flags & O_NONBLOCK_V) != 0;
  auto fd = fd_alloc_socket(sock, nonblock);
  if (!fd.has_value())
    return -fd.error();
  int acc = flags & O_ACCMODE_V;
  fd_table[fd.value()].readable = acc != O_WRONLY_V;
  fd_table[fd.value()].writable = acc != O_RDONLY_V;
  fd_table[fd.value()].flags = flags;
  if (nonblock) {
    Ws2Mini *ws2 = resolve_ws2_mini();
    if (ws2 != nullptr) {
      unsigned long arg = 1;
      ws2->ioctlsocket(sock, static_cast<long>(WINCE_FIONBIO), &arg);
    }
  }
  return fd.value();
}

} // namespace

void fifo_partner_closed(uintptr_t sock) {
  Ws2Mini *ws2 = resolve_ws2_mini();
  for (int i = 0; i < MAX_FIFO_HELD; ++i) {
    if (fifo_held[i].returned == sock) {
      if (fifo_held[i].held != ~uintptr_t(0) && ws2 != nullptr) {
        ws2->shutdown(fifo_held[i].held, 2);
        ws2->closesocket(fifo_held[i].held);
      }
      fifo_held[i].returned = ~uintptr_t(0);
      fifo_held[i].held = ~uintptr_t(0);
      fifo_held[i].connected = 0;
    }
  }
}


// --- symlink / hard link markers (B7) -----------------------------------
// The filesystem has no links.  A link is a marker file
// (".wince-symlink 1\n<target>" / ".wince-hardlink 1\n<target>")
// and the path layer follows it on open/stat; lstat reports
// S_IFLNK for symlinks and the target for hard links.  Content
// is shared through the target, which is the observable part of
// link semantics; inode identity is not.

namespace {

bool read_link_marker(const char *resolved, char *target, size_t cap,
                      int *kind) {
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return false;
  HANDLE h = ::CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  heap_free(wide);
  if (h == INVALID_HANDLE_VALUE)
    return false;
  char buf[1200];
  DWORD got = 0;
  BOOL ok = ::ReadFile(h, buf, sizeof(buf) - 1, &got, nullptr);
  ::CloseHandle(h);
  if (!ok || got == 0)
    return false;
  buf[got] = '\0';
  const char *prefixes[3] = {".wince-symlink 1\n", ".wince-hardlink 1\n",
                             ".wince-symlink-dir 1\n"};
  for (int i = 0; i < 3; ++i) {
    size_t plen = str_len(prefixes[i]);
    bool match = got > plen;
    for (size_t j = 0; match && j < plen; ++j)
      if (buf[j] != prefixes[i][j])
        match = false;
    if (!match)
      continue;
    const char *src = buf + plen;
    size_t n = 0;
    while (src[n] != '\0' && src[n] != '\n')
      ++n;
    if (n == 0 || n + 1 > cap)
      return false;
    inline_memcpy(target, src, n);
    target[n] = '\0';
    *kind = i == 1 ? 4 : 3; // symlink and symlink-dir are both kind 3
    return true;
  }
  return false;
}

int link_create_resolved(const char *target, const char *resolved,
                         bool hard, bool is_dir = false) {
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return error;
  DWORD attrs = ::GetFileAttributesW(wide);
  heap_free(wide);
  if (attrs != INVALID_FILE_ATTRIBUTES)
    return EEXIST;
  char text[1200];
  const char *prefix = hard    ? ".wince-hardlink 1\n"
                       : is_dir ? ".wince-symlink-dir 1\n"
                                : ".wince-symlink 1\n";
  size_t pos = 0;
  for (const char *p = prefix; *p != '\0'; ++p)
    text[pos++] = *p;
  for (const char *p = target; *p != '\0' && pos + 2 < sizeof(text); ++p)
    text[pos++] = *p;
  text[pos++] = '\n';
  text[pos] = '\0';
  return write_marker(resolved, text, true) ? 0 : last_errno();
}

} // namespace

int symlink_create_resolved_kind(const char *target, const char *resolved,
                                 bool is_dir) {
  int rc = link_create_resolved(target, resolved, false, is_dir);
  if (rc == 0) {
    int error = 0;
    char *target_resolved = link_target_resolved(resolved, target, &error);
    if (target_resolved != nullptr) {
      partial_link_created(3, target_resolved, resolved);
      heap_free(target_resolved);
    }
  }
  return rc;
}
int symlink_create_resolved(const char *target, const char *resolved) {
  return symlink_create_resolved_kind(target, resolved, false);
}
bool symlink_is_dir_resolved(const char *resolved) {
  char target[1024];
  int kind = 0;
  if (!read_link_marker(resolved, target, sizeof(target), &kind) || kind != 3)
    return false;
  // read_link_marker accepts both headers; tell them apart by
  // re-reading the header bytes through marker_kind's reader path:
  // a dir link's target read succeeds either way, so check the
  // raw prefix directly.
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return false;
  HANDLE h = ::CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  heap_free(wide);
  if (h == INVALID_HANDLE_VALUE)
    return false;
  char buf[32];
  DWORD got = 0;
  BOOL ok = ::ReadFile(h, buf, sizeof(buf) - 1, &got, nullptr);
  ::CloseHandle(h);
  if (!ok)
    return false;
  buf[got] = '\0';
  const char *prefix = ".wince-symlink-dir 1\n";
  for (size_t i = 0; prefix[i] != '\0'; ++i)
    if (buf[i] != prefix[i])
      return false;
  return true;
}
int hardlink_create_resolved(const char *target, const char *resolved) {
  int rc = link_create_resolved(target, resolved, true);
  if (rc == 0)
    partial_link_created(4, target, resolved);
  return rc;
}

// Read a link marker target.  Returns kind (3/4) or 0.
int link_read_resolved(const char *resolved, char *target, size_t cap) {
  int kind = 0;
  return read_link_marker(resolved, target, cap, &kind) ? kind : 0;
}

// Resolve a link target against the link's directory into a new
// resolved path (caller frees), or nullptr with *error set.
char *link_target_resolved(const char *resolved, const char *target,
                           int *error) {
  if (target[0] == '/' || target[0] == '\\')
    return resolve_path(target, error);
  // Relative: directory part of resolved + '/' + target.
  size_t dir_len = str_len(resolved);
  while (dir_len > 1 && resolved[dir_len - 1] != '/')
    --dir_len;
  size_t target_len = str_len(target);
  auto *joined = static_cast<char *>(heap_alloc(dir_len + target_len + 1));
  if (joined == nullptr) {
    *error = ENOMEM;
    return nullptr;
  }
  inline_memcpy(joined, resolved, dir_len);
  inline_memcpy(joined + dir_len, target, target_len + 1);
  char *out = resolve_path(joined, error);
  heap_free(joined);
  return out;
}

int marker_kind(const char *resolved) {
  char buf[64];
  size_t len = 0;
  if (!read_marker(resolved, buf, sizeof(buf), &len))
    return 0;
  int port = 0, role = 0;
  if (parse_marker(buf, "fifo", &port, &role))
    return 1;
  if (parse_marker(buf, "unix", &port, &role))
    return 2;
  char target[64];
  int kind = 0;
  if (read_link_marker(resolved, target, sizeof(target), &kind))
    return kind;
  return 0;
}

int fifo_create_resolved(const char *resolved) {
  char text[64];
  format_marker(text, sizeof(text), "fifo", 0, 0);
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return error;
  DWORD attrs = ::GetFileAttributesW(wide);
  heap_free(wide);
  if (attrs != INVALID_FILE_ATTRIBUTES)
    return EEXIST;
  return write_marker(resolved, text, true) ? 0 : last_errno();
}

char *temp_dir_path(char *buf, size_t cap) {
  WCHAR wide_temp[256];
  DWORD got = ::GetTempPathW(256, wide_temp);
  if (got > 0 && got < 256) {
    __wince_utf16_to_utf8(buf, cap, wide_temp);
    for (char *p = buf; *p != '\0'; ++p)
      if (*p == '\\')
        *p = '/';
    size_t n = str_len(buf);
    while (n > 1 && buf[n - 1] == '/')
      buf[--n] = '\0';
    if (buf[0] != '\0')
      return buf;
  }
  const char *fallback = cwd();
  size_t n = str_len(fallback);
  if (n + 1 > cap)
    return nullptr;
  inline_memcpy(buf, fallback, n + 1);
  return buf;
}

int fifo_open_resolved(const char *resolved, int flags, int *error) {
  int acc = flags & O_ACCMODE_V;
  bool nonblock = (flags & O_NONBLOCK_V) != 0;
  if ((flags & O_DIRECTORY_V) != 0) {
    *error = ENOTDIR;
    return -1;
  }
  if ((flags & (O_CREAT_V | O_EXCL_V)) == (O_CREAT_V | O_EXCL_V)) {
    *error = EEXIST;
    return -1;
  }
  Ws2Mini *ws2 = resolve_ws2_mini();
  if (ws2 == nullptr) {
    *error = EIO;
    return -1;
  }
  if (acc == O_RDWR_V) {
    // Immediate success; reads see our own writes (self-pair).
    uintptr_t a = 0, b = 0;
    int rc = loopback_pair(ws2, &a, &b);
    if (rc != 0) {
      *error = rc;
      return -1;
    }
    fifo_held_register(a, b);
    int fd = alloc_fifo_fd(a, flags);
    if (fd < 0) {
      fifo_partner_closed(a);
      ws2->closesocket(a);
      *error = -fd;
      return -1;
    }
    return fd;
  }
  int role = acc == O_RDONLY_V ? 1 : 2;
  for (;;) {
    int port = 0, wait_role = 0;
    {
      MarkerLock lock(resolved);
      char buf[128];
      size_t len = 0;
      if (!read_marker(resolved, buf, sizeof(buf), &len) ||
          !parse_marker(buf, "fifo", &port, &wait_role)) {
        *error = ENOENT;
        return -1;
      }
      if (port == 0) {
        if (nonblock && role == 2) {
          *error = ENXIO; // no reader
          return -1;
        }
        // Become the waiter: listener + pair + proxy thread.
        uintptr_t listener = ws2->socket(2, 1, 0);
        SockaddrInMini addr = loopback_mini(0);
        uintptr_t pair_a = 0, pair_b = 0;
        bool ok = listener != ~uintptr_t(0) &&
                  ws2->bind(listener, &addr, sizeof(addr)) == 0 &&
                  ws2->listen(listener, 1) == 0;
        int addrlen = sizeof(addr);
        if (ok)
          ok = ws2->getsockname(listener, &addr, &addrlen) == 0;
        if (ok)
          ok = loopback_pair(ws2, &pair_a, &pair_b) == 0;
        if (!ok) {
          if (listener != ~uintptr_t(0))
            ws2->closesocket(listener);
          *error = EIO;
          return -1;
        }
        int listen_port =
            static_cast<int>((addr.port << 8) | (addr.port >> 8)) & 0xffff;
        char text[64];
        format_marker(text, sizeof(text), "fifo", listen_port, role);
        write_marker(resolved, text, false);
        FifoHeld *slot = fifo_held_register(pair_a, pair_b);
        auto *proxy = static_cast<FifoProxy *>(heap_alloc(sizeof(FifoProxy)));
        if (proxy == nullptr) {
          ws2->closesocket(listener);
          *error = ENOMEM;
          return -1;
        }
        proxy->ws2 = ws2;
        proxy->listener = listener;
        proxy->held = pair_b;
        proxy->slot = slot;
        HANDLE thread =
            ::CreateThread(nullptr, 64 * 1024, fifo_proxy_thread, proxy, 0,
                           nullptr);
        if (thread != nullptr)
          ::CloseHandle(thread);
        int fd = alloc_fifo_fd(pair_a, flags);
        if (fd < 0) {
          *error = -fd;
          return -1;
        }
        if (nonblock)
          return fd; // reader: immediate success
        // Blocking open: wait for the peer to connect.
        while (slot == nullptr || slot->connected == 0)
          ::Sleep(5);
        if (slot != nullptr && slot->connected < 0) {
          fd_close(fd);
          *error = EIO;
          return -1;
        }
        return fd;
      }
    }
    if (wait_role != role) {
      // Peer is waiting: connect to it.
      uintptr_t sock = ws2->socket(2, 1, 0);
      SockaddrInMini addr = loopback_mini(static_cast<uint16_t>(port));
      if (sock == ~uintptr_t(0) ||
          ws2->connect(sock, &addr, sizeof(addr)) != 0) {
        if (sock != ~uintptr_t(0))
          ws2->closesocket(sock);
        // Stale marker (waiter died): clear and retry as waiter.
        MarkerLock lock(resolved);
        char buf[128];
        size_t len = 0;
        int cur_port = 0, cur_role = 0;
        if (read_marker(resolved, buf, sizeof(buf), &len) &&
            parse_marker(buf, "fifo", &cur_port, &cur_role) &&
            cur_port == port) {
          char text[64];
          format_marker(text, sizeof(text), "fifo", 0, 0);
          write_marker(resolved, text, false);
        }
        continue;
      }
      {
        MarkerLock lock(resolved);
        char buf[128];
        size_t len = 0;
        int cur_port = 0, cur_role = 0;
        if (read_marker(resolved, buf, sizeof(buf), &len) &&
            parse_marker(buf, "fifo", &cur_port, &cur_role) &&
            cur_port == port) {
          char text[64];
          format_marker(text, sizeof(text), "fifo", 0, 0);
          write_marker(resolved, text, false);
        }
      }
      int fd = alloc_fifo_fd(sock, flags);
      if (fd < 0) {
        ws2->closesocket(sock);
        *error = -fd;
        return -1;
      }
      return fd;
    }
    // Same role already waiting.
    if (nonblock) {
      if (role == 2) {
        *error = ENXIO;
        return -1;
      }
      // Extra nonblocking reader: pair end that stays empty
      // (documented limit above).
      uintptr_t a = 0, b = 0;
      int rc = loopback_pair(ws2, &a, &b);
      if (rc != 0) {
        *error = rc;
        return -1;
      }
      fifo_held_register(a, b);
      int fd = alloc_fifo_fd(a, flags);
      if (fd < 0) {
        fifo_partner_closed(a);
        ws2->closesocket(a);
        *error = -fd;
        return -1;
      }
      return fd;
    }
    ::Sleep(20);
  }
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL


namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace {

// --- handle duplication without a process handle -----------------------
// Measured on QEMU (probe 12/13): DuplicateHandle with the desktop
// current-process pseudo-handle (HANDLE)-1 fails EBADF
// (ERROR_INVALID_HANDLE) on this device, and there is no
// GetCurrentProcess import to ask for the real value.  So a file
// handle the fd layer knows -- still in the table, or detached
// through __wince_fd_detach_handle / an earlier duplication, which
// registers its resolved path and access here -- is duplicated by
// reopening the same path with the same access and seeking the
// clone to the source's current position.  Classification:
// Partial.  The clone is a real, independently closable native
// handle to the same file, but it is a second open file
// description: positions move independently after duplication
// (desktop DuplicateHandle shares one position), record locks are
// not shared, and a file deleted since the original open cannot
// be cloned (ENOENT, honestly).  Foreign handles (mutex/event/
// thread/process, or a CreateFileW handle the layer never saw)
// fall through to DuplicateHandle with a runtime-resolved
// GetCurrentProcess when coredll provides one by name -- the same
// runtime-resolution pattern process.cpp uses for OpenProcess --
// and otherwise fail ENOTSUP rather than inventing a handle.
// Registry entries are dropped when the handle is adopted back
// into the table; a caller who CloseHandles a registered handle
// directly leaves a stale entry, so a later handle reusing the
// value could be mistaken for the registered file.  That is the
// price of tracking ownership the layer handed out; adoption and
// duplication are the tracked paths.
struct DetachedHandle {
  HANDLE handle;
  char *path; // resolved '/'-path, owned
  int flags;
  bool readable;
  bool writable;
  bool append;
};
DetachedHandle *detached_handles = nullptr;
size_t detached_count = 0;
size_t detached_capacity = 0;

void register_detached_handle(HANDLE handle, const char *path, int flags,
                              bool readable, bool writable, bool append) {
  if (handle == nullptr || path == nullptr)
    return;
  lock_fd_table();
  for (size_t i = 0; i < detached_count; ++i) {
    if (detached_handles[i].handle == handle) {
      unlock_fd_table();
      return; // already tracked; first registration wins
    }
  }
  if (detached_count == detached_capacity) {
    size_t cap = detached_capacity == 0 ? 16 : detached_capacity * 2;
    auto *grown = static_cast<DetachedHandle *>(
        heap_realloc(detached_handles, cap * sizeof(DetachedHandle)));
    if (grown == nullptr) {
      unlock_fd_table();
      return; // duplication of this handle will fail honestly
    }
    detached_handles = grown;
    detached_capacity = cap;
  }
  char *copy = str_dup(path);
  if (copy == nullptr) {
    unlock_fd_table();
    return;
  }
  detached_handles[detached_count++] = {handle, copy, flags, readable,
                                        writable, append};
  unlock_fd_table();
}

// Remove and return the registry entry for `handle`, if any.
// The caller owns the returned path.
bool take_detached_handle(HANDLE handle, char **path, int *flags,
                          bool *readable, bool *writable, bool *append) {
  lock_fd_table();
  for (size_t i = 0; i < detached_count; ++i) {
    if (detached_handles[i].handle != handle)
      continue;
    *path = detached_handles[i].path;
    *flags = detached_handles[i].flags;
    *readable = detached_handles[i].readable;
    *writable = detached_handles[i].writable;
    *append = detached_handles[i].append;
    detached_handles[i] = detached_handles[--detached_count];
    unlock_fd_table();
    return true;
  }
  unlock_fd_table();
  return false;
}

HANDLE reopen_clone(HANDLE source, const char *path, int flags, bool readable,
                    bool writable, bool append, int *error) {
  int conv_error = 0;
  WCHAR *wide = resolved_to_utf16(path, &conv_error);
  if (wide == nullptr) {
    *error = conv_error;
    return nullptr;
  }
  DWORD access = (readable ? GENERIC_READ : 0) | (writable ? GENERIC_WRITE : 0);
  HANDLE clone = ::CreateFileW(wide, access, FILE_SHARE_RW, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  heap_free(wide);
  if (clone == INVALID_HANDLE_VALUE) {
    *error = last_errno();
    return nullptr;
  }
  // Start the clone at the source's current position; the two
  // positions are independent from here on (see above).
  int32_t high = 0;
  DWORD low = ::SetFilePointer(source, 0, &high, FILE_CURRENT);
  if (low != INVALID_SET_FILE_POINTER || ::GetLastError() == 0) {
    int32_t clone_high = high;
    ::SetFilePointer(clone, static_cast<int32_t>(low), &clone_high, FILE_BEGIN);
  }
  register_detached_handle(clone, path, flags, readable, writable, append);
  return clone;
}

} // namespace

int fd_for_handle(HANDLE handle) {
  if (handle == nullptr)
    return -1;
  for (int i = 0; i < MAX_FDS; ++i)
    if (fd_table[i].kind == FdKind::FILE && fd_table[i].handle == handle)
      return i;
  return -1;
}

HANDLE duplicate_handle(HANDLE handle, int *error) {
  *error = 0;
  if (handle == nullptr || handle == INVALID_HANDLE_VALUE) {
    *error = EINVAL;
    return nullptr;
  }
  int fd = fd_for_handle(handle);
  if (fd >= 0 && fd_table[fd].path != nullptr) {
    FdEntry &e = fd_table[fd];
    return reopen_clone(handle, e.path, e.flags, e.readable, e.writable,
                        e.append, error);
  }
  // Detached registry: copy the entry out under the lock (the
  // entry itself stays; the source remains owned by the caller).
  char *path = nullptr;
  int flags = 0;
  bool readable = false, writable = false, append = false;
  lock_fd_table();
  for (size_t i = 0; i < detached_count; ++i) {
    if (detached_handles[i].handle == handle) {
      path = str_dup(detached_handles[i].path);
      flags = detached_handles[i].flags;
      readable = detached_handles[i].readable;
      writable = detached_handles[i].writable;
      append = detached_handles[i].append;
      break;
    }
  }
  unlock_fd_table();
  if (path != nullptr) {
    HANDLE clone =
        reopen_clone(handle, path, flags, readable, writable, append, error);
    heap_free(path);
    return clone;
  }
  // Foreign handle: native duplication needs a real current
  // process handle.  Resolve GetCurrentProcess by name at runtime
  // (no new import); absent that, refuse honestly.
  using GetCurrentProcessFn = HANDLE (*)();
  static GetCurrentProcessFn get_current_process = nullptr;
  static volatile int32_t get_current_process_state = 0;
  if (get_current_process_state == 0) {
    static const WCHAR coredll[] = {'c', 'o', 'r', 'e', 'd', 'l', 'l', '.',
                                    'd', 'l', 'l', 0};
    HANDLE module = ::GetModuleHandleW(coredll);
    if (module != nullptr)
      get_current_process = reinterpret_cast<GetCurrentProcessFn>(
          ::GetProcAddressA(module, "GetCurrentProcess"));
    ::InterlockedExchange(&get_current_process_state,
                          get_current_process != nullptr ? 1 : 2);
  }
  if (get_current_process == nullptr) {
    *error = ENOTSUP;
    return nullptr;
  }
  HANDLE self = get_current_process();
  HANDLE dup = nullptr;
  if (!::DuplicateHandle(self, handle, self, &dup, 0, 0,
                         2 /* DUPLICATE_SAME_ACCESS */)) {
    *error = last_errno();
    return nullptr;
  }
  return dup;
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

// --- os::wince base contracts (fd table family + __wince_open) -----
// Contract: rust/os-wince-report.md 4.1 in the toolchain record.
// Borrowed lookups return the native object behind a descriptor or
// null / INVALID_SOCKET for synthetic descriptors (directory,
// /dev/null, stdio, pipe proxy, extension) and for the wrong kind;
// the caller must not close a borrowed result.  Detach removes the
// descriptor without closing the native object and transfers
// ownership; on failure the descriptor is untouched.  Adopt takes
// ownership on success only; on failure (-1, errno set) ownership
// stays with the caller.  Classification: (2)似ているが違う --
// the fd table is a compatibility layer over native objects, so
// ownership transfer has to go through the table (refcounts,
// trash tracking) instead of a raw DuplicateHandle+close in std.
extern "C" {

void *__wince_fd_to_handle(int fd) {
  using namespace LIBC_NAMESPACE::wince;
  return fd_handle(fd);
}

void *__wince_fd_detach_handle(int fd) {
  using namespace LIBC_NAMESPACE::wince;
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind != FdKind::FILE)
    return nullptr;
  FdEntry &e = fd_table[fd];
  HANDLE handle = e.handle;
  if (handle == nullptr)
    return nullptr;
  if (e.refcount != nullptr && *e.refcount > 1) {
    // dup'd slots share this handle.  Transfer a duplicate so the
    // other descriptors keep working; the table keeps the
    // original.  The duplicate is the fd-layer reopen clone (see
    // duplicate_handle): a second description at the same
    // position, not a shared one -- Partial, stated there.
    int dup_error = 0;
    HANDLE dup = duplicate_handle(handle, &dup_error);
    if (dup == nullptr) {
      LIBC_NAMESPACE::libc_errno = dup_error;
      return nullptr; // descriptor untouched
    }
    drop_rec_locks(e.path);
    refcount_dec(e.refcount);
    if (__wince_ext_fd_closed != nullptr)
      __wince_ext_fd_closed(fd);
    lock_fd_table();
    clear_entry(e);
    unlock_fd_table();
    return dup;
  }
  // Sole owner: hand over the handle itself.  Trash tracking for
  // an unlinked-but-open file follows the handle value: dropping
  // it from the pending list lets the sweep retry the delete
  // after the caller closes it (the attempt while it is still
  // open fails with a sharing violation and the entry stays).
  // Remember path/access so the detached handle can still be
  // duplicated or installed as a std handle (duplicate_handle).
  register_detached_handle(handle, e.path, e.flags, e.readable, e.writable,
                           e.append);
  drop_rec_locks(e.path);
  drop_flocks(e.refcount);
  heap_free(e.path);
  heap_free(e.refcount);
  lock_fd_table();
  clear_entry(e);
  unlock_fd_table();
  if (__wince_ext_fd_closed != nullptr)
    __wince_ext_fd_closed(fd);
  pending_delete_handle_closed(handle);
  return handle;
}

int __wince_handle_to_fd(void *handle) {
  using namespace LIBC_NAMESPACE::wince;
  HANDLE h = static_cast<HANDLE>(handle);
  if (h == nullptr || h == INVALID_HANDLE_VALUE) {
    LIBC_NAMESPACE::libc_errno = EINVAL;
    return -1;
  }
  // Adopting a handle the table already owns would double-close
  // it; that is a caller ownership error, refused honestly.
  for (int i = 0; i < MAX_FDS; ++i)
    if (fd_table[i].kind == FdKind::FILE && fd_table[i].handle == h) {
      LIBC_NAMESPACE::libc_errno = EINVAL;
      return -1;
    }
  int fd = alloc_fd();
  if (fd < 0) {
    LIBC_NAMESPACE::libc_errno = EMFILE;
    return -1;
  }
  FdEntry &e = fd_table[fd];
  clear_entry(e);
  e.kind = FdKind::FILE;
  e.handle = h;
  char *path = nullptr;
  int flags = 0;
  bool readable = false, writable = false, append = false;
  if (take_detached_handle(h, &path, &flags, &readable, &writable, &append)) {
    // A handle this layer detached or duplicated earlier: its
    // path and access are known exactly, restore them.
    e.path = path;
    e.flags = flags;
    e.readable = readable;
    e.writable = writable;
    e.append = append;
  } else {
    e.flags = O_RDWR_V;
    // Access mode of a foreign adopted handle is not queryable
    // here; readable/writable are both claimed and the native
    // ReadFile / WriteFile reports the real restriction as an
    // errno.
    e.readable = true;
    e.writable = true;
  }
  return fd;
}

uint32_t __wince_fd_to_socket(int fd) {
  using namespace LIBC_NAMESPACE::wince;
  auto sock = fd_socket(fd);
  return sock.has_value() ? static_cast<uint32_t>(sock.value())
                          : ~uint32_t(0); // INVALID_SOCKET
}

uint32_t __wince_fd_detach_socket(int fd) {
  using namespace LIBC_NAMESPACE::wince;
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind != FdKind::SOCKET)
    return ~uint32_t(0);
  FdEntry &e = fd_table[fd];
  if (e.refcount != nullptr && *e.refcount > 1)
    // dup'd socket descriptors share the SOCKET and the device
    // has no WSADuplicateSocket (api.h), so there is no second
    // native object to transfer.  Fail with the descriptor
    // untouched rather than double-owning the socket; closing
    // the duplicates first makes detach succeed.
    return ~uint32_t(0);
  uint32_t sock = static_cast<uint32_t>(e.sock);
  drop_rec_locks(e.path);
  drop_flocks(e.refcount);
  heap_free(e.path);
  heap_free(e.refcount);
  lock_fd_table();
  clear_entry(e);
  unlock_fd_table();
  if (__wince_ext_fd_closed != nullptr)
    __wince_ext_fd_closed(fd);
  return sock;
}

int __wince_socket_to_fd(uint32_t socket) {
  using namespace LIBC_NAMESPACE::wince;
  if (socket == ~uint32_t(0)) {
    LIBC_NAMESPACE::libc_errno = EINVAL;
    return -1;
  }
  for (int i = 0; i < MAX_FDS; ++i)
    if (fd_table[i].kind == FdKind::SOCKET &&
        fd_table[i].sock == static_cast<uintptr_t>(socket)) {
      LIBC_NAMESPACE::libc_errno = EINVAL;
      return -1;
    }
  auto fd = fd_alloc_socket(static_cast<uintptr_t>(socket), false);
  if (!fd.has_value()) {
    LIBC_NAMESPACE::libc_errno = fd.error();
    return -1;
  }
  return fd.value();
}

// open() with native share mode and creation attributes.
// share_mode is the FILE_SHARE_* mask (only READ/WRITE exist on
// CE; -1 = the POSIX layer default READ|WRITE, 0 = exclusive).
// attributes is the FILE_ATTRIBUTE_* mask applied at creation
// (0 = NORMAL).  Unknown bits are EINVAL, never silently dropped
// (FILE_SHARE_DELETE makes every CE open fail; design/posix.md 9).
// mode follows POSIX creation semantics for the one bit the
// filesystem can represent: no owner-write bit creates the file
// read-only.  Path resolution, link markers, trash emulation and
// synthetic devices are exactly open()'s.
int __wince_open(const char *path, int flags, int mode, int share_mode,
                 uint32_t attributes) {
  using namespace LIBC_NAMESPACE::wince;
  if (path == nullptr) {
    LIBC_NAMESPACE::libc_errno = EFAULT;
    return -1;
  }
  if (share_mode < -1 ||
      (share_mode >= 0 &&
       (static_cast<uint32_t>(share_mode) &
        ~(FILE_SHARE_READ | FILE_SHARE_WRITE)) != 0)) {
    LIBC_NAMESPACE::libc_errno = EINVAL;
    return -1;
  }
  // FILE_ATTRIBUTE_* values the CE filesystem represents:
  // READONLY/HIDDEN/SYSTEM/ARCHIVE/NORMAL.  Anything else
  // (DIRECTORY, TEMPORARY, OFFLINE, encryption/compression
  // desktop bits, ...) is refused instead of ignored.
  constexpr uint32_t KNOWN_ATTRS = 0x00000001u /* READONLY */ |
                                   0x00000002u /* HIDDEN */ |
                                   0x00000004u /* SYSTEM */ |
                                   0x00000020u /* ARCHIVE */ |
                                   0x00000080u /* NORMAL */;
  if ((attributes & ~KNOWN_ATTRS) != 0) {
    LIBC_NAMESPACE::libc_errno = EINVAL;
    return -1;
  }
  uint32_t attrs = attributes;
  if ((flags & O_CREAT_V) != 0 && (mode & 0200) == 0)
    attrs |= 0x00000001u; // read-only creation
  if ((attrs & 0x00000080u) != 0 && (attrs & ~0x00000080u) != 0)
    attrs &= ~0x00000080u; // NORMAL only stands alone
  int error = 0;
  char *resolved = resolve_at(AT_FDCWD_VALUE, path, &error);
  if (resolved == nullptr) {
    LIBC_NAMESPACE::libc_errno = error;
    return -1;
  }
  auto fd = open_resolved(resolved, flags, share_mode, attrs);
  if (!fd.has_value()) {
    heap_free(resolved);
    LIBC_NAMESPACE::libc_errno = fd.error();
    return -1;
  }
  return fd.value();
}


// __wince_open plus native access_mode / FILE_FLAG_* / QoS
// (contracts.h).  Translation, bit by bit -- unknown or
// unhonorable bits are EINVAL/EPERM, never dropped:
//   access_mode: passed verbatim as the CreateFileW desired
//     access for regular files; the descriptor's readable/
//     writable/append are derived from it (GENERIC_READ/
//     FILE_READ_DATA -> read, GENERIC_WRITE/FILE_WRITE_DATA ->
//     write, FILE_APPEND_DATA -> append+write, GENERIC_ALL/
//     MAXIMUM_ALLOWED -> read+write).  Execute-only and zero
//     access open for metadata/execute and do not become read
//     access; combined with create/truncate they are EINVAL.
//   custom_flags: WRITE_THROUGH/NO_BUFFERING/RANDOM_ACCESS/
//     SEQUENTIAL_SCAN/DELETE_ON_CLOSE/OPEN_NO_RECALL pass to
//     CreateFileW (hints and native semantics alike; a device
//     rejection surfaces as the open error); OVERLAPPED ->
//     O_NONBLOCK descriptor; OPEN_REPARSE_POINT -> O_NOFOLLOW;
//     BACKUP_SEMANTICS -> directory open with any access;
//     POSIX_SEMANTICS (case-sensitive names) cannot be honored
//     on this filesystem -> EINVAL; FIRST_PIPE_INSTANCE is for
//     named pipes, not file open -> EINVAL.  DELETE_ON_CLOSE on
//     a synthetic device/fifo/directory is EINVAL (no native
//     file object to delete on close).
//   security_qos_flags: SECURITY_SQOS_PRESENT with anonymous or
//     identification level is honored (single-user identity);
//     impersonation/delegation -> EPERM; a level or tracking
//     bit without SQOS_PRESENT, EFFECTIVE_ONLY without an
//     impersonation level, or unknown bits -> EINVAL.
int __wince_open_ex(const char *path, int flags, int mode,
                    const __wince_open_ex_options *options) {
  using namespace LIBC_NAMESPACE::wince;
  auto fail = [](int error) {
    LIBC_NAMESPACE::libc_errno = error;
    return -1;
  };
  if (path == nullptr || options == nullptr)
    return fail(EFAULT);
  if ((options->present & ~0x1Fu) != 0)
    return fail(EINVAL);
  int share_mode = (options->present & 1u) != 0 ? options->share_mode : -1;
  uint32_t attributes =
      (options->present & 2u) != 0 ? options->attributes : 0;
  if ((options->present & 16u) != 0) {
    uint32_t qos = options->security_qos_flags;
    constexpr uint32_t SQOS_PRESENT = 0x00100000u;
    constexpr uint32_t KNOWN_QOS = SQOS_PRESENT | 0x00030000u /* level */ |
                                   0x00040000u /* context tracking */ |
                                   0x00080000u /* effective only */;
    if ((qos & ~KNOWN_QOS) != 0)
      return fail(EINVAL);
    if (qos != 0 && (qos & SQOS_PRESENT) == 0)
      return fail(EINVAL);
    uint32_t level = (qos >> 16) & 0x3u; // 0 anon, 1 ident, 2 imp, 3 deleg
    if ((qos & SQOS_PRESENT) != 0 && level >= 2)
      return fail(EPERM);
    if ((qos & 0x00080000u) != 0 && level < 2)
      return fail(EINVAL);
  }
  uint32_t native_access = ~uint32_t(0);
  bool readable = (flags & O_ACCMODE_V) != O_WRONLY_V;
  bool writable = (flags & O_ACCMODE_V) != O_RDONLY_V;
  if ((options->present & 4u) != 0) {
    uint32_t access = options->access_mode;
    constexpr uint32_t KNOWN_ACCESS =
        0x80000000u /* GENERIC_READ */ | 0x40000000u /* GENERIC_WRITE */ |
        0x20000000u /* GENERIC_EXECUTE */ | 0x10000000u /* GENERIC_ALL */ |
        0x02000000u /* MAXIMUM_ALLOWED */ |
        0x01000000u /* ACCESS_SYSTEM_SECURITY */ |
        0x00100000u /* SYNCHRONIZE */ | 0x00080000u /* WRITE_OWNER */ |
        0x00040000u /* WRITE_DAC */ | 0x00020000u /* READ_CONTROL */ |
        0x00010000u /* DELETE */ | 0x000001FFu /* FILE_* specific */;
    if ((access & ~KNOWN_ACCESS) != 0)
      return fail(EINVAL);
    bool read = (access & (0x80000000u | 0x10000000u | 0x02000000u |
                           0x00000001u /* FILE_READ_DATA */)) != 0;
    bool write = (access & (0x40000000u | 0x10000000u | 0x02000000u |
                            0x00000002u /* FILE_WRITE_DATA */)) != 0;
    bool append = (access & 0x00000004u /* FILE_APPEND_DATA */) != 0;
    if (!read && !write && !append &&
        (flags & (O_CREAT_V | O_TRUNC_V)) != 0)
      return fail(EINVAL);
    readable = read;
    writable = write || append;
    flags &= ~O_ACCMODE_V;
    flags |= read && writable ? O_RDWR_V
             : writable       ? O_WRONLY_V
                              : O_RDONLY_V;
    if (append)
      flags |= O_APPEND_V;
    native_access = access;
  }
  uint32_t native_flags = 0;
  bool backup_semantics = false;
  bool delete_on_close = false;
  if ((options->present & 8u) != 0) {
    uint32_t custom = options->custom_flags;
    constexpr uint32_t WRITE_THROUGH = 0x80000000u;
    constexpr uint32_t OVERLAPPED = 0x40000000u;
    constexpr uint32_t NO_BUFFERING = 0x20000000u;
    constexpr uint32_t RANDOM_ACCESS = 0x10000000u;
    constexpr uint32_t SEQUENTIAL_SCAN = 0x08000000u;
    constexpr uint32_t DELETE_ON_CLOSE = 0x04000000u;
    constexpr uint32_t BACKUP_SEMANTICS = 0x02000000u;
    constexpr uint32_t POSIX_SEMANTICS = 0x01000000u;
    constexpr uint32_t OPEN_REPARSE_POINT = 0x00200000u;
    constexpr uint32_t OPEN_NO_RECALL = 0x00100000u;
    constexpr uint32_t FIRST_PIPE_INSTANCE = 0x00080000u;
    constexpr uint32_t KNOWN_CUSTOM =
        WRITE_THROUGH | OVERLAPPED | NO_BUFFERING | RANDOM_ACCESS |
        SEQUENTIAL_SCAN | DELETE_ON_CLOSE | BACKUP_SEMANTICS |
        POSIX_SEMANTICS | OPEN_REPARSE_POINT | OPEN_NO_RECALL |
        FIRST_PIPE_INSTANCE;
    if ((custom & ~KNOWN_CUSTOM) != 0)
      return fail(EINVAL);
    if ((custom & (POSIX_SEMANTICS | FIRST_PIPE_INSTANCE)) != 0)
      return fail(EINVAL);
    native_flags = custom & (WRITE_THROUGH | NO_BUFFERING | RANDOM_ACCESS |
                             SEQUENTIAL_SCAN | DELETE_ON_CLOSE |
                             OPEN_NO_RECALL);
    if ((custom & OVERLAPPED) != 0)
      flags |= O_NONBLOCK_V;
    if ((custom & OPEN_REPARSE_POINT) != 0)
      flags |= O_NOFOLLOW_V;
    backup_semantics = (custom & BACKUP_SEMANTICS) != 0;
    delete_on_close = (custom & DELETE_ON_CLOSE) != 0;
  }
  // Share/attributes validation and creation-mode handling are
  // __wince_open's; reuse it when no native access/flags need the
  // open_resolved path, so the two cannot drift.
  if (native_access == ~uint32_t(0) && native_flags == 0 &&
      !backup_semantics)
    return __wince_open(path, flags, mode, share_mode, attributes);
  if (share_mode < -1 ||
      (share_mode >= 0 &&
       (static_cast<uint32_t>(share_mode) &
        ~(FILE_SHARE_READ | FILE_SHARE_WRITE)) != 0))
    return fail(EINVAL);
  constexpr uint32_t KNOWN_ATTRS = 0x00000001u | 0x00000002u | 0x00000004u |
                                   0x00000020u | 0x00000080u;
  if ((attributes & ~KNOWN_ATTRS) != 0)
    return fail(EINVAL);
  uint32_t attrs = attributes;
  if ((flags & O_CREAT_V) != 0 && (mode & 0200) == 0)
    attrs |= 0x00000001u;
  if ((attrs & 0x00000080u) != 0 && (attrs & ~0x00000080u) != 0)
    attrs &= ~0x00000080u;
  int error = 0;
  char *resolved = resolve_at(AT_FDCWD_VALUE, path, &error);
  if (resolved == nullptr)
    return fail(error);
  if (delete_on_close && marker_kind(resolved) != 0) {
    heap_free(resolved);
    return fail(EINVAL);
  }
  auto fd = open_resolved(resolved, flags, share_mode, attrs, native_access,
                          native_flags, backup_semantics);
  if (!fd.has_value()) {
    heap_free(resolved);
    return fail(fd.error());
  }
  if (delete_on_close && fd_kind(fd.value()) != FdKind::FILE) {
    // Synthetic device or directory: no native object carries
    // delete-on-close.  The open itself had no side effect on
    // those kinds (create/truncate of a device is not a thing),
    // so close and report honestly.
    fd_close(fd.value());
    return fail(EINVAL);
  }
  // The descriptor's access is the mask's, not the POSIX bits':
  // execute-only/metadata opens are neither readable nor writable.
  fd_table[fd.value()].readable = readable;
  fd_table[fd.value()].writable = writable;
  return fd.value();
}

// seek + transfer as one fd-table operation (FileExt::seek_read /
// seek_write): cursor ends after the bytes transferred; append
// descriptors append on write and the offset is ignored there.
int64_t __wince_seek_read(int fd, void *buf, size_t len, uint64_t offset) {
  using namespace LIBC_NAMESPACE::wince;
  if (offset > static_cast<uint64_t>(INT64_MAX)) {
    LIBC_NAMESPACE::libc_errno = EINVAL;
    return -1;
  }
  auto sought = fd_seek(fd, static_cast<int64_t>(offset), 0);
  if (!sought.has_value()) {
    LIBC_NAMESPACE::libc_errno = sought.error();
    return -1;
  }
  IoResult result = fd_read(fd, buf, len);
  if (result.error != 0) {
    LIBC_NAMESPACE::libc_errno = result.error;
    return -1;
  }
  return static_cast<int64_t>(result.value);
}
int64_t __wince_seek_write(int fd, const void *buf, size_t len,
                           uint64_t offset) {
  using namespace LIBC_NAMESPACE::wince;
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FdKind::FREE) {
    LIBC_NAMESPACE::libc_errno = EBADF;
    return -1;
  }
  if (!fd_table[fd].append) {
    if (offset > static_cast<uint64_t>(INT64_MAX)) {
      LIBC_NAMESPACE::libc_errno = EINVAL;
      return -1;
    }
    auto sought = fd_seek(fd, static_cast<int64_t>(offset), 0);
    if (!sought.has_value()) {
      LIBC_NAMESPACE::libc_errno = sought.error();
      return -1;
    }
  }
  IoResult result = fd_write(fd, buf, len);
  if (result.error != 0) {
    LIBC_NAMESPACE::libc_errno = result.error;
    return -1;
  }
  return static_cast<int64_t>(result.value);
}

} // extern "C"
