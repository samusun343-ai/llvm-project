//===-- WinCE child-process layer (posix_spawn/wait/kill) -------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// See process.h for the mapping and its honest limits.  The spawn
// descriptor is a small length-prefixed binary file; its format is
// private to this file (parent writer and child reader ship in the
// same libc), versioned by the magic word.
//
//===----------------------------------------------------------------------===//

#include "src/__support/OSUtil/wince/process.h"

#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/complete.h"
#include "src/__support/OSUtil/wince/contracts.h"
#include "src/__support/libc_errno.h"
#include "src/__support/OSUtil/wince/errno.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/macros/config.h"
#include "src/string/memory_utils/inline_memcpy.h"

#include <stddef.h>
#include <stdint.h>

// setenv is the public entrypoint; the descriptor applier runs
// during __wince_libc_init, before any user code, and the
// EnvironmentManager behind setenv is safe to touch then.
extern "C" int setenv(const char *name, const char *value, int overwrite);
extern "C" int unsetenv(const char *name);
extern "C" int umask(int mask);
// Strong, not weak: a weak reference to a public symbol creates
// a COFF weak-external definition that satisfies the symbol, so
// the archive member defining environ is never extracted and
// crt0's strong reference (main's envp) binds to address 0 --
// every sample that did not otherwise pull the environment
// manager wedged dereferencing it before main.  The environ TU
// itself is a single pointer with no dependencies, so pulling
// it unconditionally costs nothing; the manager behind
// getenv/setenv is already pulled by the strong references
// above.
extern "C" char **environ;
extern "C" char *getenv(const char *name);
// This process's argv as recorded from the spawn descriptor
// (WSP3 tail, written by proc_spawn in the parent and applied
// below before main), or nullptr for a launcher-started
// process whose command line only the crt saw.  daemon()
// (partial.cpp, strong extern "C" reference) re-executes
// with it so the daemon image's main receives the original
// arguments.
// Owned by the descriptor applier; never freed.
extern "C" char **__wince_program_argv = nullptr;
// Socket-layer hook (socket.cpp), weak: a socket fd is being
// proxied into a spawned child over the pipe-proxy base
// `base`.  Returns 1 when the socket is a connected AF_UNIX
// end, so the descriptor can mark the child's pipe-file fd
// as a unix-socket end (ancillary data then brokers over
// `base` instead of the same-process queue).  Absent when
// the socket layer is not linked -- then no socket fd can
// exist to proxy in the first place.
extern "C" __attribute__((weak)) int __wince_socket_proxy_started(
    uintptr_t sock, const char *base);
extern "C" int raise(int sig);
// posix2 hooks (weak): job control / cooperative signal queue,
// broker-child entry, debug-agent start.  See posix2.h items 1/5/11.
extern "C" {
__attribute__((weak)) int __wince_posix2_job_signal(int32_t pid, int sig);
__attribute__((weak)) int __wince_posix2_job_event(int32_t pid, int *sig_out,
                                                   int consume);
__attribute__((weak)) void __wince_posix2_broker_check(void);
__attribute__((weak)) void __wince_posix2_agent_start(void);
}
// Weak hooks into the Partial layer (partial.cpp): descriptor v2
// blob (identity/rlimits/affinity/prctl), RLIMIT_NPROC gate, and
// rusage child accounting.  Weak so spawn-only programs do not
// pull the ext layer in.
extern "C" __attribute__((weak)) int __wince_partial_desc_write(
    unsigned char *out, int cap);
// apply_identity=0 when a WSPX tail already installed the resolved
// child identity (the WSP2 identity is the parent's and must not
// clobber it or a pre-exec setuid).
extern "C" __attribute__((weak)) void __wince_partial_desc_apply(
    const unsigned char *data, int len, int apply_identity);
extern "C" __attribute__((weak)) int __wince_partial_check_nproc(
    int child_count);
extern "C" __attribute__((weak)) void __wince_partial_note_child(
    int32_t pid, int64_t elapsed_ns, int status);

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace {

// --- small string helpers (no libc string dependency) --------------------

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

bool str_has_prefix(const char *s, const char *prefix) {
  for (size_t i = 0; prefix[i] != '\0'; ++i)
    if (s[i] != prefix[i])
      return false;
  return true;
}

char *str_dup(const char *s) {
  size_t n = str_len(s);
  auto *out = static_cast<char *>(heap_alloc(n + 1));
  if (out != nullptr)
    inline_memcpy(out, s, n + 1);
  return out;
}

// Join dir + '/' + name into a fresh allocation (dir may be "/").
char *path_join(const char *dir, const char *name) {
  size_t dl = str_len(dir);
  size_t nl = str_len(name);
  bool slash = dl == 0 || dir[dl - 1] != '/';
  auto *out = static_cast<char *>(heap_alloc(dl + (slash ? 1 : 0) + nl + 1));
  if (out == nullptr)
    return nullptr;
  inline_memcpy(out, dir, dl);
  size_t pos = dl;
  if (slash)
    out[pos++] = '/';
  inline_memcpy(out + pos, name, nl + 1);
  return out;
}

// --- opt-in spawn tracing (see fd.h) ------------------------------------
// Raw handle appends only: no heap, no fd table, so tracing
// cannot contend with the machinery it observes beyond its
// own lock.  The path comes from WINCE_TRACE_FILE; unset
// means off (one getenv on first use, then cached).

CRITICAL_SECTION trace_lock;
volatile int32_t trace_state = 0; // 0=uninit 1=initing 2=ready
HANDLE trace_handle = nullptr;    // INVALID_HANDLE_VALUE = off

void trace_lock_acquire() {
  if (trace_state != 2) {
    if (::InterlockedCompareExchange(&trace_state, 1, 0) == 0) {
      ::InitializeCriticalSection(&trace_lock);
      ::InterlockedExchange(&trace_state, 2);
    } else {
      while (trace_state != 2)
        ::Sleep(0);
    }
  }
  ::EnterCriticalSection(&trace_lock);
}

void trace_append_int(char *buf, size_t *pos, int64_t v) {
  char digits[20];
  int nd = 0;
  bool neg = v < 0;
  uint64_t u = neg ? static_cast<uint64_t>(-v) : static_cast<uint64_t>(v);
  do {
    digits[nd++] = static_cast<char>('0' + u % 10);
    u /= 10;
  } while (u != 0);
  if (neg)
    buf[(*pos)++] = '-';
  while (nd > 0)
    buf[(*pos)++] = digits[--nd];
}

} // namespace

extern "C" void __wince_trace(const char *event, int32_t a, int32_t b) {
  // Never block the observed system on tracing: if another
  // thread is mid-event (or wedged in the trace write), drop
  // this event instead of queueing behind it.
  if (trace_state == 2 && !::TryEnterCriticalSection(&trace_lock))
    return;
  if (trace_state != 2)
    trace_lock_acquire();
  if (trace_handle == nullptr) {
    trace_handle = INVALID_HANDLE_VALUE;
    const char *path = getenv("WINCE_TRACE_FILE");
    if (path != nullptr && path[0] != '\0') {
      WCHAR wide[512];
      size_t n = 0;
      bool ok = true;
      for (const char *p = path; *p != '\0'; ++p) {
        if (n + 1 >= 512 || static_cast<unsigned char>(*p) >= 0x80) {
          ok = false;
          break;
        }
        wide[n++] = static_cast<WCHAR>(*p == '/' ? '\\' : *p);
      }
      wide[n] = 0;
      if (ok)
        trace_handle = ::CreateFileW(
            wide, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_ALWAYS, 0, nullptr);
    }
  }
  if (trace_handle != INVALID_HANDLE_VALUE) {
    char buf[160];
    size_t pos = 0;
    trace_append_int(buf, &pos, ::GetTickCount());
    buf[pos++] = ' ';
    for (const char *p = event; *p != '\0' && pos < 120; ++p)
      buf[pos++] = *p;
    buf[pos++] = ' ';
    trace_append_int(buf, &pos, a);
    buf[pos++] = ' ';
    trace_append_int(buf, &pos, b);
    buf[pos++] = '\n';
    ::SetFilePointer(trace_handle, 0, nullptr, FILE_END);
    DWORD written = 0;
    ::WriteFile(trace_handle, buf, static_cast<DWORD>(pos), &written,
                nullptr);
    // No FlushFileBuffers: a flush to the SD card can wedge
    // and would hold trace_lock (and the filesystem) with it.
  }
  ::LeaveCriticalSection(&trace_lock);
}

void wince_trace(const char *event, int32_t a, int32_t b) {
  __wince_trace(event, a, b);
}
namespace {

bool is_absolute(const char *path) {
  return path[0] == '/' || path[0] == '\\';
}

bool has_separator(const char *path) {
  for (const char *p = path; *p != '\0'; ++p)
    if (*p == '/' || *p == '\\')
      return true;
  return false;
}

// Resolve `path` against an explicit base directory (the spawn
// cwd), returning a normalised absolute '/'-path.  Caller frees.
char *resolve_against(const char *base, const char *path, int *error) {
  if (is_absolute(path))
    return resolve_path(path, error);
  char *joined = path_join(base, path);
  if (joined == nullptr) {
    *error = ENOMEM;
    return nullptr;
  }
  char *resolved = resolve_path(joined, error);
  heap_free(joined);
  return resolved;
}

bool file_exists_resolved(const char *resolved, bool *is_dir) {
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return false;
  DWORD attrs = ::GetFileAttributesW(wide);
  heap_free(wide);
  if (attrs == INVALID_FILE_ATTRIBUTES)
    return false;
  if (is_dir != nullptr)
    *is_dir = (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
  return true;
}

// --- registry lock --------------------------------------------------------
// Lazily initialised CRITICAL_SECTION, same pattern as heap.cpp.

CRITICAL_SECTION registry_lock;
volatile int32_t registry_lock_state = 0; // 0=uninit, 1=initialising, 2=ready

void lock_registry() {
  if (registry_lock_state != 2) {
    if (::InterlockedCompareExchange(&registry_lock_state, 1, 0) == 0) {
      ::InitializeCriticalSection(&registry_lock);
      ::InterlockedExchange(&registry_lock_state, 2);
    } else {
      while (registry_lock_state != 2)
        ::Sleep(0);
    }
  }
  ::EnterCriticalSection(&registry_lock);
}

void unlock_registry() { ::LeaveCriticalSection(&registry_lock); }

// --- child registry -------------------------------------------------------

[[maybe_unused]] constexpr int MAX_CHILDREN = 64;

struct Child {
  int32_t pid = 0; // 0 = free slot
  HANDLE process = nullptr;
  HANDLE thread = nullptr;
  int killed_sig = 0;   // signal that terminated it via proc_kill
  char *descriptor = nullptr; // descriptor file to clean up on reap
  int32_t pgid = 0;
  int32_t sid = 0;
  // Async-pipe bases (spawn extension): pipe files to delete on
  // reap.  Proxy bases: heap array of pipe-proxy bases whose
  // proxy threads watch `process`; kept so pid detach can move
  // the watch to its internal duplicate handle.
  char *async_bases[3] = {nullptr, nullptr, nullptr};
  char **proxy_bases = nullptr;
  size_t proxy_base_count = 0;
  uint32_t native_pid = 0; // CreateProcess process_id, for detach
  uint32_t start_tick = 0; // spawn tick, for rusage child accounting
};

// Children detached through __wince_pid_detach_handle: the
// caller owns the process handle and waitpid no longer knows
// the pid, but descriptor/async-pipe cleanup still has to
// happen when the child exits.  An internal duplicate handle
// watches for exit; sweep_detached() (called from spawn, wait
// and detach) does the cleanup opportunistically.
struct DetachedChild {
  int32_t pid = 0; // 0 = free slot
  HANDLE watch = nullptr;
  char *descriptor = nullptr;
  char *async_bases[3] = {nullptr, nullptr, nullptr};
  char **proxy_bases = nullptr;
  size_t proxy_base_count = 0;
};
DetachedChild detached_children[64];

Child children[MAX_CHILDREN];
// Native (untruncated) exit codes, retained after reap so
// os::wince::process::ExitStatusExt::native_code can read the
// full u32 the POSIX wait status truncates to 8 bits (B5).
struct NativeExit {
  int32_t pid = 0;
  uint32_t code = 0;
};
NativeExit native_exits[64];
int native_exit_next = 0;
int32_t parent_pid = 1; // set from the spawn descriptor, if any
// A launcher-started process belongs to the launcher's group and
// session (id 1), not to a group of its own: that is what makes
// setsid() legal for it, as for a shell-started program.  A
// spawned child's descriptor overwrites both.
int32_t parent_pgid_state = 1;
int32_t parent_sid_state = 1;
int32_t self_pgid_state = 1;
int32_t self_sid_state = 1;
bool self_session_leader = false;
// Own synthetic pid: 0 until allocated from the device-wide
// registry below or supplied by the spawn descriptor.
int32_t self_pid_state = 0;
thread_local SpawnOverride next_spawn_override{};
thread_local bool next_spawn_override_set = false;
thread_local int32_t spawn_parent_pid_override = 0;

// --- synthetic pid registry ---------------------------------------
// The device has no GetCurrentProcessId (verified against the
// generated coredll.def; see api.h), so pids are synthetic.  A
// per-process counter is not enough: two launcher-started
// processes would both be pid 1 and their children would collide
// at 1000.  Allocation therefore goes through a device-wide
// registry: a named mutex serialises a counter file in the temp
// directory.  Every process built on this layer -- root or
// spawned child -- draws a distinct pid from it, which is the
// observable part of pid semantics (uniqueness among live
// processes, stable for the process lifetime, parent/child
// distinctness).  The value is not a kernel pid and means
// nothing to foreign processes; that is the stated contract.
int32_t allocate_synthetic_pid() {
  static const WCHAR mutex_name[] = {'w','i','n','c','e','-','p','i','d',
                                     '-','r','e','g','i','s','t','r','y',0};
  HANDLE mutex = ::CreateMutexW(nullptr, 0, mutex_name);
  bool mutex_held = false;
  if (mutex != nullptr) {
    // Bounded wait: a wedged or abandoned registry mutex must
    // not wedge getpid() forever (measured on device: a spawned
    // child calling getpid never returned).  On timeout proceed
    // without the lock; the counter race can then only burn or
    // duplicate a number in the worst case, which is strictly
    // better than hanging the caller.
    DWORD wait_rc = ::WaitForSingleObject(mutex, 3000);
    mutex_held = wait_rc == WAIT_OBJECT_0 || wait_rc == 0x80u; // WAIT_ABANDONED
  }
  int32_t pid = 0;
  WCHAR wide_temp[256];
  DWORD got = ::GetTempPathW(256, wide_temp);
  if (got > 0 && got < 240) {
    // <temp>\.wince-pid-registry
    static const char leaf[] = "\\.wince-pid-registry";
    size_t n = 0;
    while (wide_temp[n] != 0)
      ++n;
    while (n > 0 && wide_temp[n - 1] == '\\')
      --n;
    for (size_t i = 0; leaf[i] != '\0'; ++i)
      wide_temp[n++] = static_cast<WCHAR>(leaf[i]);
    wide_temp[n] = 0;
    HANDLE h = ::CreateFileW(wide_temp, GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_RW, nullptr, OPEN_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      char buf[32] = {};
      DWORD read = 0;
      uint32_t next = 1000;
      if (::ReadFile(h, buf, sizeof(buf) - 1, &read, nullptr) && read > 0) {
        uint32_t v = 0;
        bool any = false;
        for (DWORD i = 0; i < read && buf[i] >= '0' && buf[i] <= '9'; ++i) {
          v = v * 10 + static_cast<uint32_t>(buf[i] - '0');
          any = true;
        }
        if (any && v >= 1000 && v < 0x40000000u)
          next = v;
      }
      pid = static_cast<int32_t>(next);
      uint32_t following = next + 1;
      if (following >= 0x40000000u)
        following = 1000;
      char out[32];
      size_t pos = 0;
      char digits[12];
      size_t nd = 0;
      uint32_t v = following;
      do {
        digits[nd++] = static_cast<char>('0' + v % 10);
        v /= 10;
      } while (v != 0);
      while (nd > 0)
        out[pos++] = digits[--nd];
      out[pos++] = '\n';
      ::SetFilePointer(h, 0, nullptr, FILE_BEGIN);
      DWORD written = 0;
      ::WriteFile(h, out, static_cast<DWORD>(pos), &written, nullptr);
      ::SetEndOfFile(h);
      ::CloseHandle(h);
    }
  }
  if (mutex != nullptr) {
    if (mutex_held)
      ::ReleaseMutex(mutex);
    ::CloseHandle(mutex);
  }
  if (pid == 0) {
    // Registry unreachable (no temp directory): fall back to a
    // tick/random value in the same range rather than pid 1,
    // which would collide with every other root process.
    unsigned int r = 0;
    ::rand_s(&r);
    pid = static_cast<int32_t>(100000u + ((::GetTickCount() ^ r) % 900000u));
  }
  return pid;
}

// Own pid, allocating on first use.  Callers must not hold the
// registry lock (allocation takes a named mutex and does file
// I/O, but never the child-registry lock).
int32_t ensure_self_pid() {
  if (self_pid_state == 0) {
    int32_t pid = allocate_synthetic_pid();
    // Two threads may race here; the loser adopts the winner's
    // value so the process reports one pid.  The burned number
    // is never reused, which preserves uniqueness.
    int32_t prev = ::InterlockedCompareExchange(&self_pid_state, pid, 0);
    if (prev != 0)
      return prev;
  }
  return self_pid_state;
}

Child *find_child(int32_t pid) {
  for (int i = 0; i < MAX_CHILDREN; ++i)
    if (children[i].pid == pid)
      return &children[i];
  return nullptr;
}

// --- CreateProcessW -------------------------------------------------------
// Direct ordinal import (@493, declared in api.h).  The signature
// is the Win32 contract form; STARTUPINFO/PROCESS_INFORMATION
// layouts are in api.h.  CE ignores the security/inherit/
// environment parameters, which is exactly why env/cwd/stdio
// travel in the descriptor.

// --- ws2 runtime resolution (pipe proxy + child connect) -----------------
// ws2.dll exports are named (82 named exports, design/socket.md),
// so name lookup is the documented route here and keeps this layer
// free of a link-time ws2 import: programs that never spawn with
// piped stdio never load ws2 through us.

struct Ws2 {
  int (*startup)(uint16_t, void *);
  int (*send)(uintptr_t, const char *, int, int);
  int (*recv)(uintptr_t, char *, int, int);
  int (*shutdown)(uintptr_t, int);
  int (*ioctlsocket)(uintptr_t, int32_t, uint32_t *);
  int (*getlasterror)(void);
};

Ws2 *resolve_ws2() {
  static Ws2 ws2;
  static volatile int32_t state = 0; // 0=uninit 1=busy 2=ready 3=failed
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
    ws2.send = reinterpret_cast<decltype(ws2.send)>(sym("send"));
    ws2.recv = reinterpret_cast<decltype(ws2.recv)>(sym("recv"));
    ws2.shutdown = reinterpret_cast<decltype(ws2.shutdown)>(sym("shutdown"));
    ws2.ioctlsocket =
        reinterpret_cast<decltype(ws2.ioctlsocket)>(sym("ioctlsocket"));
    ws2.getlasterror =
        reinterpret_cast<decltype(ws2.getlasterror)>(sym("WSAGetLastError"));
    ok = ws2.startup && ws2.send && ws2.recv && ws2.shutdown &&
         ws2.ioctlsocket && ws2.getlasterror;
  }
  if (ok) {
    // WSADATA is opaque here; 1024 bytes is the socket layer's
    // measured-safe reservation (design/socket.md).
    static unsigned char wsadata[1024];
    ok = ws2.startup(0x0202, wsadata) == 0 ||
         ws2.startup(0x0101, wsadata) == 0;
  }
  ::InterlockedExchange(&state, ok ? 2 : 3);
  return ok ? &ws2 : nullptr;
}

// --- pipe proxy (file-backed) --------------------------------------------
// A dup2 of a socket/pipe fd into the child cannot hand the child
// the socket itself: measured on device, a child that calls
// WSAStartup/socket/connect while the parent holds a listening
// socket wedges inside ws2, and send() on the parent's SOCKET
// value wedges too (SOCKETs are per-process handles here).  So the
// cross-process leg is a pair of temp files (the alternative
// transport), and each side keeps a real socket locally:
//
//   parent: pipe_sock <-> proxy thread <-> <base>.in / <base>.out
//   child:  target fd (PIPE_FILE, fd.cpp) <-> files directly
//
// <base>.in carries parent->child bytes, <base>.out child->parent.
// EOF is a marker file (<base>.in.eof / <base>.out.eof) created
// after the last byte is appended; the child copy thread also
// rewrites <base>.alive once a second so the parent can tell a
// killed child (no .out.eof will ever come) from a quiet one and
// still deliver EOF to the parent's reader.  The pipe fd is
// dup'd for the proxy so the caller's close of its copy does
// not close the socket under the proxy; the proxy holds
// its own dup'd slot (start_pipe_proxy) and its final fd_close
// on that slot releases the last reference.  Holding only an
// extra refcount on the caller's slot is not enough: the
// caller's close frees the slot number, and the proxy's later
// fd_close on that number would close whatever unrelated fd
// reused it (the intermittent output() spawn wedge).

bool proxy_send_all(Ws2 *ws2, uintptr_t sock, const char *buf, int len) {
  while (len > 0) {
    int n = ws2->send(sock, buf, len, 0);
    if (n <= 0)
      return false;
    buf += n;
    len -= n;
  }
  return true;
}

// Nonblocking recv: >0 bytes, 0 = EOF, -1 = would block,
 // -2 = error.  The proxy threads poll with this instead of
 // ws2 select(): measured on device, a child wedges inside
 // WSAStartup/socket creation while another process sits in
 // ws2 select(), which is exactly the parent proxy's posture
 // during spawn.
int proxy_recv_poll(Ws2 *ws2, uintptr_t sock, char *buf, int cap) {
  // Toggle FIONBIO around the recv (the socket layer's own
  // MSG_DONTWAIT pattern) so the application's fd keeps its
  // blocking semantics on the shared socket.
  uint32_t arg = 1;
  ws2->ioctlsocket(sock, static_cast<int32_t>(WINCE_FIONBIO), &arg);
  int n = ws2->recv(sock, buf, cap, 0);
  int error = n < 0 ? ws2->getlasterror() : 0;
  arg = 0;
  ws2->ioctlsocket(sock, static_cast<int32_t>(WINCE_FIONBIO), &arg);
  if (n > 0)
    return n;
  if (n == 0)
    return 0;
  return error == 10035 ? -1 : -2; // WSAEWOULDBLOCK
}

// "<base><suffix>" heap copy, caller frees.
char *proxy_path(const char *base, const char *suffix) {
  size_t bl = str_len(base), sl = str_len(suffix);
  auto *out = static_cast<char *>(heap_alloc(bl + sl + 1));
  if (out == nullptr)
    return nullptr;
  inline_memcpy(out, base, bl);
  inline_memcpy(out + bl, suffix, sl + 1);
  return out;
}

// "<base><suffix>" into a caller buffer (proxy threads: no heap).
bool proxy_path_into(char *out, size_t cap, const char *base,
                     const char *suffix) {
  size_t bl = str_len(base), sl = str_len(suffix);
  if (bl + sl + 1 > cap)
    return false;
  inline_memcpy(out, base, bl);
  inline_memcpy(out + bl, suffix, sl + 1);
  return true;
}

// Proxy file I/O goes through raw HANDLEs, never the fd table:
// the proxy threads run concurrently with the application (and,
// in the child, with libc init itself), and the fd table has no
// lock.  Paths here are resolved '/'-paths.  Conversion is on
// the stack: the proxy threads must not contend for the heap
// with the application either.
bool proxy_path_wide(const char *path, WCHAR *wide, size_t cap) {
  size_t out = 0;
  const auto *s = reinterpret_cast<const unsigned char *>(path);
  while (*s != 0) {
    uint32_t cp;
    if (*s < 0x80) {
      cp = *s++;
    } else if ((*s & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
      cp = ((*s & 0x1F) << 6) | (s[1] & 0x3F);
      s += 2;
    } else if ((*s & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 &&
               (s[2] & 0xC0) == 0x80) {
      cp = ((*s & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
      s += 3;
    } else if ((*s & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 &&
               (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
      cp = ((*s & 0x07) << 18) | ((s[1] & 0x3F) << 12) |
           ((s[2] & 0x3F) << 6) | (s[3] & 0x3F);
      s += 4;
    } else {
      return false;
    }
    if (cp == '/')
      cp = '\\';
    if (cp < 0x10000) {
      if (out + 1 >= cap)
        return false;
      wide[out++] = static_cast<WCHAR>(cp);
    } else {
      if (out + 2 >= cap)
        return false;
      cp -= 0x10000;
      wide[out++] = static_cast<WCHAR>(0xD800 + (cp >> 10));
      wide[out++] = static_cast<WCHAR>(0xDC00 + (cp & 0x3FF));
    }
  }
  wide[out] = 0;
  return true;
}

bool proxy_file_exists(const char *path) {
  WCHAR wide[1024];
  if (!proxy_path_wide(path, wide, 1024))
    return false;
  DWORD attrs = ::GetFileAttributesW(wide);
  return attrs != INVALID_FILE_ATTRIBUTES &&
         (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}


HANDLE proxy_open(const char *path, DWORD access, DWORD disposition) {
  WCHAR wide[1024];
  if (!proxy_path_wide(path, wide, 1024))
    return INVALID_HANDLE_VALUE;
  return ::CreateFileW(wide, access, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       nullptr, disposition, 0, nullptr);
}

// Append bytes to a proxy data file (created by the parent).
bool proxy_append(const char *path, const char *buf, size_t len) {
  HANDLE handle =
      proxy_open(path, GENERIC_WRITE, OPEN_ALWAYS);
  if (handle == INVALID_HANDLE_VALUE)
    return false;
  ::SetFilePointer(handle, 0, nullptr, FILE_END);
  size_t done = 0;
  bool ok = true;
  while (done < len) {
    DWORD written = 0;
    if (!::WriteFile(handle, buf + done,
                     static_cast<DWORD>(len - done), &written,
                     nullptr) ||
        written == 0) {
      ok = false;
      break;
    }
    done += written;
  }
  ::CloseHandle(handle);
  return ok;
}

void proxy_touch(const char *path) { proxy_append(path, "", 0); }

// Handle-based variants: the proxy threads keep the data files
// open instead of open/close per poll -- measured on device,
// repeated SD-card opens from both proxy threads starve and
// intermittently wedge unrelated file I/O in the child.
bool proxy_append_handle(HANDLE handle, const char *buf, size_t len) {
  if (handle == INVALID_HANDLE_VALUE)
    return false;
  ::SetFilePointer(handle, 0, nullptr, FILE_END);
  size_t done = 0;
  while (done < len) {
    DWORD written = 0;
    if (!::WriteFile(handle, buf + done,
                     static_cast<DWORD>(len - done), &written,
                     nullptr) ||
        written == 0)
      return false;
    done += written;
  }
  return true;
}

size_t proxy_tail_handle(HANDLE handle, int64_t *offset, char *buf,
                         size_t cap) {
  if (handle == INVALID_HANDLE_VALUE)
    return 0;
  ::SetFilePointer(handle, static_cast<int32_t>(*offset), nullptr,
                   FILE_BEGIN);
  DWORD got = 0;
  if (!::ReadFile(handle, buf, static_cast<DWORD>(cap), &got, nullptr))
    return 0;
  *offset += static_cast<int64_t>(got);
  return got;
}

void proxy_delete(const char *path) {
  WCHAR wide[1024];
  if (proxy_path_wide(path, wide, 1024))
    ::DeleteFileW(wide);
}

// Temp directory as a resolved '/'-path (GetTempPathW, else cwd).
// Writes into buf; returns buf or nullptr.  (fd.cpp has the same
// logic for its own temp files; this layer cannot reach it.)
const char *proxy_temp_dir(char *buf, size_t cap) {
  buf[0] = '\0';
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
  }
  if (buf[0] != '\0')
    return buf;
  const char *dir = cwd();
  if (dir == nullptr || str_len(dir) + 1 > cap)
    return nullptr;
  inline_memcpy(buf, dir, str_len(dir) + 1);
  return buf;
}

struct ParentProxy {
  Ws2 *ws2;
  int pipe_fd;
  uintptr_t pipe_sock;
  char *base; // owned
  // Direction, when the spawn target fixes it: a pipe dup'd
  // onto the child's stdout/stderr carries child->parent
  // data only, so the proxy never recv-polls the parent end
  // (each poll toggles FIONBIO on the socket; doing that at
  // 40 Hz against a peer whose reader thread is blocked in
  // recv, while the child is starting, is needless ws2
  // concurrency).  stdin and generic fds stay bidirectional.
  bool recv_from_parent;
  // Child process handle (borrowed from the children
  // registry, not owned), attached by proc_spawn after
  // CreateProcess: the proxy starts during file-action
  // evaluation, before the child exists.  The proxy watches
  // it for child death instead of a heartbeat file/thread
  // in the child.  nullptr until attached (or if spawn
  // failed); waitpid detaches it before closing the handle.
  // DuplicateHandle on the process handle wedged the device
  // during child startup (shapes probe B), so no dup.
  volatile HANDLE child_process;
};

// Registry of live proxies, keyed by base path, so
// proc_spawn can attach the child handle after creation.
[[maybe_unused]] constexpr int MAX_PARENT_PROXIES = 128;
ParentProxy *parent_proxies[MAX_PARENT_PROXIES];
CRITICAL_SECTION proxy_registry_lock;
volatile int32_t proxy_registry_state = 0;
void lock_proxy_registry() {
  if (proxy_registry_state != 2) {
    if (::InterlockedCompareExchange(&proxy_registry_state, 1, 0) ==
        0) {
      ::InitializeCriticalSection(&proxy_registry_lock);
      ::InterlockedExchange(&proxy_registry_state, 2);
    } else {
      while (proxy_registry_state != 2)
        ::Sleep(0);
    }
  }
  ::EnterCriticalSection(&proxy_registry_lock);
}
void unlock_proxy_registry() {
  ::LeaveCriticalSection(&proxy_registry_lock);
}
bool proxy_base_eq(const char *a, const char *b) {
  if (a == nullptr || b == nullptr)
    return false;
  while (*a != '\0' && *a == *b) {
    ++a;
    ++b;
  }
  return *a == *b;
}
void register_parent_proxy(ParentProxy *proxy) {
  lock_proxy_registry();
  for (int i = 0; i < MAX_PARENT_PROXIES; ++i)
    if (parent_proxies[i] == nullptr) {
      parent_proxies[i] = proxy;
      break;
    }
  unlock_proxy_registry();
}
void unregister_parent_proxy(ParentProxy *proxy) {
  lock_proxy_registry();
  for (int i = 0; i < MAX_PARENT_PROXIES; ++i)
    if (parent_proxies[i] == proxy)
      parent_proxies[i] = nullptr;
  unlock_proxy_registry();
}
void detach_child_from_proxies(HANDLE process) {
  lock_proxy_registry();
  for (int i = 0; i < MAX_PARENT_PROXIES; ++i) {
    ParentProxy *proxy = parent_proxies[i];
    if (proxy != nullptr && proxy->child_process == process)
      proxy->child_process = nullptr;
  }
  unlock_proxy_registry();
}
void attach_child_to_proxy(const char *base, HANDLE process) {
  lock_proxy_registry();
  for (int i = 0; i < MAX_PARENT_PROXIES; ++i) {
    ParentProxy *proxy = parent_proxies[i];
    if (proxy != nullptr && proxy->child_process == nullptr &&
        proxy_base_eq(proxy->base, base)) {
      proxy->child_process = process;
      break;
    }
  }
  unlock_proxy_registry();
}

// Delete the four files of a pipe base and free the base.
void delete_pipe_base(char *base) {
  if (base == nullptr)
    return;
  const char *suffixes[] = {".in", ".out", ".in.eof", ".out.eof", ".alive"};
  for (const char *suffix : suffixes) {
    char *path = proxy_path(base, suffix);
    if (path != nullptr) {
      proxy_delete(path);
      heap_free(path);
    }
  }
  heap_free(base);
}

void free_proxy_bases(char **bases, size_t count) {
  for (size_t i = 0; i < count; ++i)
    heap_free(bases[i]);
  heap_free(bases);
}

// Opportunistic cleanup of detached children that have exited
// (see DetachedChild).  Called from spawn/wait/detach; never
// blocks.  Records the native exit code like reap does, so
// __wince_child_native_exit_code keeps working after detach.
void sweep_detached() {
  for (auto &entry : detached_children) {
    if (entry.pid == 0 || entry.watch == nullptr)
      continue;
    if (::WaitForSingleObject(entry.watch, 0) != WAIT_OBJECT_0)
      continue;
    DWORD code = 127;
    ::GetExitCodeProcess(entry.watch, &code);
    lock_registry();
    native_exits[native_exit_next].pid = entry.pid;
    native_exits[native_exit_next].code = code;
    native_exit_next = (native_exit_next + 1) % 64;
    // Claim the slot under the lock so a concurrent sweep does
    // not clean it twice.
    DetachedChild claimed = entry;
    entry = DetachedChild{};
    unlock_registry();
    detach_child_from_proxies(claimed.watch);
    ::CloseHandle(claimed.watch);
    if (claimed.descriptor != nullptr) {
      unlink_resolved(claimed.descriptor);
      heap_free(claimed.descriptor);
    }
    for (char *base : claimed.async_bases)
      delete_pipe_base(base);
    free_proxy_bases(claimed.proxy_bases, claimed.proxy_base_count);
  }
}

// Proxy fds awaiting close by waitpid (after reap).
int deferred_proxy_fds[128];
volatile int32_t deferred_proxy_count = 0;
void queue_proxy_fd_close(int fd) {
  int32_t i = ::InterlockedIncrement(&deferred_proxy_count) - 1;
  if (i < 128)
    deferred_proxy_fds[i] = fd;
}
void drain_proxy_fd_closes() {
  int32_t n = ::InterlockedExchange(&deferred_proxy_count, 0);
  if (n > 128)
    n = 128;
  for (int32_t i = 0; i < n; ++i) {
    wince_trace("reap-close-fd", deferred_proxy_fds[i], 0);
    fd_close(deferred_proxy_fds[i]);
  }
}

DWORD parent_proxy_thread(void *param) {
  auto *proxy = static_cast<ParentProxy *>(param);
  Ws2 *ws2 = proxy->ws2;
  char in_path[1024], out_path[1024], in_eof[1024], out_eof[1024],
      alive[1024];
  bool paths_ok =
      proxy_path_into(in_path, sizeof(in_path), proxy->base, ".in") &&
      proxy_path_into(out_path, sizeof(out_path), proxy->base, ".out") &&
      proxy_path_into(in_eof, sizeof(in_eof), proxy->base, ".in.eof") &&
      proxy_path_into(out_eof, sizeof(out_eof), proxy->base, ".out.eof") &&
      proxy_path_into(alive, sizeof(alive), proxy->base, ".alive");
  HANDLE in_handle = paths_ok ? proxy_open(in_path, GENERIC_WRITE,
                                           OPEN_ALWAYS)
                              : INVALID_HANDLE_VALUE;
  HANDLE out_handle = paths_ok ? proxy_open(out_path, GENERIC_READ,
                                            OPEN_ALWAYS)
                               : INVALID_HANDLE_VALUE;
  bool pipe_open = proxy->recv_from_parent;  // parent -> child direction live
  bool child_open = true; // child -> parent direction live
  wince_trace("proxy-thread", proxy->pipe_fd, 0);
  int64_t out_offset = 0;
  DWORD last_alive_tick = ::GetTickCount();
  bool child_attached_once = false;
  DWORD last_alive_check = 0;
  DWORD last_eof_check = 0;
  char buf[4096];
  int32_t loop_count = 0;
  while (pipe_open || child_open) {
    if ((++loop_count % 80) == 0)
      wince_trace("proxy-loop", proxy->pipe_fd,
                  (pipe_open ? 1 : 0) | (child_open ? 2 : 0));
    bool moved = false;
    if (pipe_open) {
      int n = proxy_recv_poll(ws2, proxy->pipe_sock, buf, sizeof(buf));
      if (loop_count == 1)
        wince_trace("proxy-recv-first", proxy->pipe_fd, n);
      if (n > 0) {
        if (proxy_append_handle(in_handle, buf,
                                static_cast<size_t>(n)))
          moved = true;
      } else if (n != -1) {
        wince_trace("proxy-recv-eof", proxy->pipe_fd, n);
        pipe_open = false;
        if (paths_ok)
          proxy_touch(in_eof);
      }
    }
    if (child_open && paths_ok) {
      size_t n = proxy_tail_handle(out_handle, &out_offset, buf,
                                   sizeof(buf));
      if (n > 0) {
        wince_trace("proxy-tail", proxy->pipe_fd,
                    static_cast<int32_t>(n));
        moved = true;
        if (!proxy_send_all(ws2, proxy->pipe_sock, buf,
                            static_cast<int>(n))) {
          wince_trace("proxy-send-fail", proxy->pipe_fd,
                      static_cast<int32_t>(n));
          // The application's end is gone; neither direction
          // has a peer any more.
          child_open = false;
          pipe_open = false;
        }
      } else if (::GetTickCount() - last_eof_check >= 100 &&
                 proxy_file_exists(out_eof)) {
        wince_trace("proxy-eof", proxy->pipe_fd,
                    static_cast<int32_t>(out_offset));
        child_open = false;
        // Deliver EOF to the parent's reader now.  The child
        // fd is closed, so the parent->child direction has no
        // reader either: close it too instead of polling
        // recv on the pipe socket forever.  The old loop kept
        // pipe_open true until the application closed its end,
        // leaking one proxy thread per piped spawn (two for
        // Command::output) that toggled FIONBIO and polled ws2
        // every 25ms for the rest of the process lifetime;
        // repeated spawns accumulated them until spawn wedged.
        ws2->shutdown(proxy->pipe_sock, 1); // SD_SEND
        pipe_open = false;
        proxy_touch(in_eof);
      } else if (::GetTickCount() - last_alive_check >= 500) {
        // Child death without an EOF marker (killed / crashed
        // / exit() path): watch the child process handle
        // attached by proc_spawn.  No heartbeat thread or
        // .alive file in the child any more.  If no handle was
        // attached (spawn failed after the proxy started),
        // fall back to a 10 s no-attach timeout so the proxy
        // does not leak forever.
        last_alive_check = ::GetTickCount();
        last_eof_check = last_alive_check;
        HANDLE child = proxy->child_process;
        if (child != nullptr)
          child_attached_once = true;
        bool dead =
            child != nullptr &&
            ::WaitForSingleObject(child, 0) == WAIT_OBJECT_0;
        DWORD now = ::GetTickCount();
        if (dead || (!child_attached_once && child == nullptr &&
                     now - last_alive_tick > 10000)) {
          wince_trace("proxy-child-dead", proxy->pipe_fd,
                      dead ? 1 : 0);
          // One last tail: data written before death is in
          // .out already (writes append synchronously).
          size_t tail_n = proxy_tail_handle(
              out_handle, &out_offset, buf, sizeof(buf));
          if (tail_n > 0)
            proxy_send_all(ws2, proxy->pipe_sock, buf,
                           static_cast<int>(tail_n));
          child_open = false;
          ws2->shutdown(proxy->pipe_sock, 1); // SD_SEND
          pipe_open = false; // child is gone; stdin has no reader
          proxy_touch(in_eof);
        }
      }
    }
    if (!moved)
      ::Sleep(25);
  }
  ws2->shutdown(proxy->pipe_sock, 1); // SD_SEND: parent reader sees EOF
  if (in_handle != INVALID_HANDLE_VALUE)
    ::CloseHandle(in_handle);
  if (out_handle != INVALID_HANDLE_VALUE)
    ::CloseHandle(out_handle);
  // Deferred closesocket (fd.h): closing the proxy end
  // immediately, after the reader end closed and the child
  // exited, wedges the whole device; the reaper closes it
  // serially 5 s later.  shutdown(SD_SEND) above already
  // delivered reader EOF.
  // Queue the proxy fd for closing by waitpid after reap:
  // immediate closesocket in this thread wedges the
  // device, a reaper thread/queue lock during the next
  // CreateProcess wedges it, and sleeping here accumulates
  // one thread per pipe.  shutdown(SD_SEND) above already
  // delivered reader EOF.
  queue_proxy_fd_close(proxy->pipe_fd);
  if (paths_ok) {
    proxy_delete(in_path);
    proxy_delete(out_path);
    proxy_delete(in_eof);
    proxy_delete(out_eof);
    proxy_delete(alive);
  }
  wince_trace("proxy-exit", proxy->pipe_fd, 0);
  unregister_parent_proxy(proxy);
  heap_free(proxy->base);
  heap_free(proxy);
  return 0;
}

// Start the parent side for `pipe_fd`.  On success *base_out is a
// heap copy of the proxy file base path for the descriptor.
int start_pipe_proxy(int pipe_fd, int target, char **base_out) {
  Ws2 *ws2 = resolve_ws2();
  if (ws2 == nullptr)
    return ENOSYS;
  auto sock = fd_socket(pipe_fd);
  if (!sock.has_value())
    return EBADF;
  char dir_buf[512];
  const char *dir = proxy_temp_dir(dir_buf, sizeof(dir_buf));
  if (dir == nullptr)
    return EIO;
  static volatile int32_t proxy_seq = 0;
  char *base = nullptr;
  for (int attempt = 0; attempt < 64 && base == nullptr; ++attempt) {
    int32_t seq = ::InterlockedIncrement(&proxy_seq);
    char name[64];
    const char *prefix = ".wince-pipe-";
    size_t pos = 0;
    for (const char *p = prefix; *p != '\0'; ++p)
      name[pos++] = *p;
    uint32_t numbers[2] = {::GetTickCount(), static_cast<uint32_t>(seq)};
    for (int k = 0; k < 2; ++k) {
      char digits[12];
      int nd = 0;
      uint32_t v = numbers[k];
      do {
        digits[nd++] = static_cast<char>('0' + v % 10);
        v /= 10;
      } while (v != 0);
      while (nd > 0)
        name[pos++] = digits[--nd];
      if (k == 0)
        name[pos++] = '-';
    }
    name[pos] = '\0';
    char *candidate = path_join(dir, name);
    if (candidate == nullptr)
      return ENOMEM;
    char *in_path = proxy_path(candidate, ".in");
    auto fd = fd_open_flags(AT_FDCWD_VALUE, in_path,
                            O_WRONLY_V | O_CREAT_V | O_EXCL_V);
    heap_free(in_path);
    if (!fd.has_value()) {
      heap_free(candidate);
      continue; // name collision: retry
    }
    fd_close(fd.value());
    base = candidate;
  }
  if (base == nullptr)
    return EIO;
  char *out_path = proxy_path(base, ".out");
  if (out_path != nullptr) {
    proxy_touch(out_path);
    heap_free(out_path);
  }
  // The proxy owns a dup'd slot, not a refcount on the
  // caller's slot: the caller closes its end right after
  // spawn (Command::output drops the child ends), freeing
  // that number for reuse, and the proxy's final fd_close
  // must not land on the unrelated fd that reused it.
  wince_trace("proxy-start", pipe_fd, 0);
  auto proxy_fd = fd_dup(pipe_fd, 0, -1);
  if (!proxy_fd.has_value()) {
    heap_free(base);
    return proxy_fd.error();
  }
  auto *proxy = static_cast<ParentProxy *>(heap_alloc(sizeof(ParentProxy)));
  if (proxy == nullptr) {
    fd_close(proxy_fd.value());
    heap_free(base);
    return ENOMEM;
  }
  proxy->ws2 = ws2;
  proxy->recv_from_parent = !(target == 1 || target == 2);
  proxy->child_process = nullptr;
  proxy->pipe_fd = proxy_fd.value();
  proxy->pipe_sock = sock.value();
  proxy->base = str_dup(base);
  register_parent_proxy(proxy);
  HANDLE thread = ::CreateThread(nullptr, 64 * 1024, &parent_proxy_thread,
                                 proxy, 0, nullptr);
  if (thread == nullptr) {
    unregister_parent_proxy(proxy);
    fd_close(proxy_fd.value());
    heap_free(proxy->base);
    heap_free(proxy);
    heap_free(base);
    return EAGAIN;
  }
  ::CloseHandle(thread);
  *base_out = base;
  return 0;
}

// Child side: install a PIPE_FILE fd on `target_fd`.  No ws2
// in the child at all: measured on device, a child that
// initialises ws2 / creates sockets while the parent holds
// the pipe socket wedges intermittently before main, and
// SOCKET values cannot cross processes anyway.  The fd reads
// and writes the proxy files directly (fd.cpp); the parent
// proxy bridges files <-> pipe socket.  Best effort
// (descriptor application cannot report).
void install_pipe_proxy_fd(const char *base, int target_fd, int flags = 0,
                           bool unix_end = false) {
  if (base == nullptr || base[0] == '\0')
    return;
  // flags carries the access mode for async pipes (0 = the
  // historical bidirectional pipe-proxy end).  unix_end marks
  // an inherited connected AF_UNIX socket end: sendmsg/
  // recvmsg on it broker ancillary data over the proxy base
  // (socket.cpp), instead of failing ENOTSOCK on a pipe fd.
  bool readable = flags == 0 || (flags & O_ACCMODE_V) != O_WRONLY_V;
  bool writable = flags == 0 || (flags & O_ACCMODE_V) != O_RDONLY_V;
  auto fd = fd_alloc_pipe_file_ex(base, false, readable, writable);
  if (!fd.has_value())
    return;
  if (unix_end)
    fd_mark_pipe_unix(fd.value());
  if (fd.value() != target_fd) {
    fd_dup(fd.value(), 0, target_fd);
    fd_close(fd.value());
  }
}

void install_console_fd(int target_fd, uint32_t codepage) {
  int fd = __wince_console_open(-1);
  if (fd < 0)
    return;
  if (codepage != 0)
    __wince_console_set_codepage(fd, codepage);
  if (fd != target_fd) {
    fd_dup(fd, 0, target_fd);
    fd_close(fd);
  }
}

} // namespace

// --- spawnattr ------------------------------------------------------------
// Rust base-contract setters (contracts.h) have no room in the
// 32-byte SpawnAttr (reserved1[0]=creation flags, [1]=spawn ext),
// so their state lives in this side registry keyed by the attr
// address, owning copies of the chroot path / quoting modes.
// spawnattr_init/destroy clear the entry, so address reuse cannot
// inherit stale state.  proc_spawn snapshots it under the
// registry lock and merges it with any __wince_spawn_ext; setting
// the same field through both mechanisms is EINVAL at spawn.
namespace {
struct SpawnAttrSide {
  const SpawnAttr *attr = nullptr;
  bool has_show_window = false;
  int32_t show_window = 0;
  bool desktop_set = false;
  char *chroot = nullptr;      // owned copy
  uint8_t *quoting = nullptr;  // owned copy, parallel to argv
  size_t quoting_len = 0;
  SpawnAttrSide *next = nullptr;
};
SpawnAttrSide *spawnattr_sides = nullptr;

SpawnAttrSide *spawnattr_side_find_locked(const SpawnAttr *attr) {
  for (SpawnAttrSide *s = spawnattr_sides; s != nullptr; s = s->next)
    if (s->attr == attr)
      return s;
  return nullptr;
}
SpawnAttrSide *spawnattr_side_get_locked(const SpawnAttr *attr) {
  SpawnAttrSide *s = spawnattr_side_find_locked(attr);
  if (s != nullptr)
    return s;
  s = static_cast<SpawnAttrSide *>(heap_alloc(sizeof(SpawnAttrSide)));
  if (s == nullptr)
    return nullptr;
  *s = SpawnAttrSide{};
  s->attr = attr;
  s->next = spawnattr_sides;
  spawnattr_sides = s;
  return s;
}
void spawnattr_side_free_locked(SpawnAttrSide *s) {
  heap_free(s->chroot);
  heap_free(s->quoting);
  heap_free(s);
}
void spawnattr_side_clear(const SpawnAttr *attr) {
  if (attr == nullptr)
    return;
  lock_registry();
  SpawnAttrSide **link = &spawnattr_sides;
  while (*link != nullptr) {
    if ((*link)->attr == attr) {
      SpawnAttrSide *dead = *link;
      *link = dead->next;
      spawnattr_side_free_locked(dead);
      break;
    }
    link = &(*link)->next;
  }
  unlock_registry();
}
struct SpawnAttrSideSnapshot {
  bool has_show_window = false;
  int32_t show_window = 0;
  bool desktop_set = false;
  char *chroot = nullptr;     // owned copy or nullptr
  uint8_t *quoting = nullptr; // owned copy or nullptr
  size_t quoting_len = 0;
};
int spawnattr_side_snapshot(const SpawnAttr *attr,
                            SpawnAttrSideSnapshot *out) {
  *out = SpawnAttrSideSnapshot{};
  if (attr == nullptr)
    return 0;
  lock_registry();
  SpawnAttrSide *s = spawnattr_side_find_locked(attr);
  if (s != nullptr) {
    out->has_show_window = s->has_show_window;
    out->show_window = s->show_window;
    out->desktop_set = s->desktop_set;
    if (s->chroot != nullptr) {
      out->chroot = str_dup(s->chroot);
      if (out->chroot == nullptr) {
        unlock_registry();
        return ENOMEM;
      }
    }
    if (s->quoting != nullptr && s->quoting_len > 0) {
      out->quoting =
          static_cast<uint8_t *>(heap_alloc(s->quoting_len));
      if (out->quoting == nullptr) {
        heap_free(out->chroot);
        out->chroot = nullptr;
        unlock_registry();
        return ENOMEM;
      }
      inline_memcpy(out->quoting, s->quoting, s->quoting_len);
      out->quoting_len = s->quoting_len;
    }
  }
  unlock_registry();
  return 0;
}
void spawnattr_side_snapshot_free(SpawnAttrSideSnapshot *snap) {
  heap_free(snap->chroot);
  heap_free(snap->quoting);
  snap->chroot = nullptr;
  snap->quoting = nullptr;
  snap->quoting_len = 0;
}
} // namespace


int spawnattr_init(SpawnAttr *attr) {
  if (attr == nullptr)
    return EINVAL;
  spawnattr_side_clear(attr);
  for (size_t i = 0; i < sizeof(SpawnAttr); ++i)
    reinterpret_cast<unsigned char *>(attr)[i] = 0;
  return 0;
}

int spawnattr_destroy(SpawnAttr *attr) {
  if (attr == nullptr)
    return EINVAL;
  spawnattr_side_clear(attr);
  return 0;
}

int spawnattr_setflags(SpawnAttr *attr, int16_t flags) {
  if (attr == nullptr)
    return EINVAL;
  constexpr int known = SPAWN_RESETIDS | SPAWN_SETPGROUP | SPAWN_SETSIGDEF |
                        SPAWN_SETSIGMASK | SPAWN_SETSCHEDPARAM |
                        SPAWN_SETSCHEDULER | SPAWN_USEVFORK | SPAWN_SETSID;
  if ((flags & ~known) != 0)
    return EINVAL;
  attr->flags = flags;
  return 0;
}

int spawnattr_getflags(const SpawnAttr *attr, int16_t *flags) {
  if (attr == nullptr || flags == nullptr)
    return EINVAL;
  *flags = attr->flags;
  return 0;
}

int spawnattr_setpgroup(SpawnAttr *attr, int32_t pgroup) {
  if (attr == nullptr || pgroup < 0)
    return EINVAL;
  attr->pgroup = pgroup;
  return 0;
}

int spawnattr_setsigdefault(SpawnAttr *attr, const void *sigset) {
  if (attr == nullptr || sigset == nullptr)
    return EINVAL;
  const auto *words = static_cast<const uint32_t *>(sigset);
  attr->sigdefault[0] = words[0];
  attr->sigdefault[1] = words[1];
  return 0;
}

int spawnattr_setsigmask(SpawnAttr *attr, const void *sigset) {
  if (attr == nullptr || sigset == nullptr)
    return EINVAL;
  const auto *words = static_cast<const uint32_t *>(sigset);
  attr->sigmask[0] = words[0];
  attr->sigmask[1] = words[1];
  return 0;
}

// --- file actions ---------------------------------------------------------

[[maybe_unused]] constexpr uint32_t ACTIONS_MAGIC = 0x57535041u; // 'WSPA'

int spawn_actions_init(SpawnFileActions *actions) {
  if (actions == nullptr)
    return EINVAL;
  actions->head = nullptr;
  actions->tail = nullptr;
  actions->magic = ACTIONS_MAGIC;
  actions->count = 0;
  return 0;
}

int spawn_actions_destroy(SpawnFileActions *actions) {
  if (actions == nullptr || actions->magic != ACTIONS_MAGIC)
    return EINVAL;
  SpawnFileAction *node = actions->head;
  while (node != nullptr) {
    SpawnFileAction *next = node->next;
    heap_free(node->path);
    heap_free(node);
    node = next;
  }
  actions->head = nullptr;
  actions->tail = nullptr;
  actions->magic = 0;
  actions->count = 0;
  return 0;
}

namespace {

int actions_add(SpawnFileActions *actions, int32_t type, int fd, int newfd,
                int oflag, uint32_t mode, const char *path) {
  if (actions == nullptr || actions->magic != ACTIONS_MAGIC)
    return EINVAL;
  if (fd < 0 || fd >= MAX_FDS)
    return EBADF;
  auto *node =
      static_cast<SpawnFileAction *>(heap_alloc(sizeof(SpawnFileAction)));
  if (node == nullptr)
    return ENOMEM;
  node->type = type;
  node->fd = fd;
  node->newfd = newfd;
  node->oflag = oflag;
  node->mode = mode;
  node->path = nullptr;
  node->next = nullptr;
  if (path != nullptr) {
    node->path = str_dup(path);
    if (node->path == nullptr) {
      heap_free(node);
      return ENOMEM;
    }
  }
  if (actions->tail != nullptr)
    actions->tail->next = node;
  else
    actions->head = node;
  actions->tail = node;
  ++actions->count;
  return 0;
}

} // namespace

int spawn_actions_addopen(SpawnFileActions *actions, int fd, const char *path,
                          int oflag, uint32_t mode) {
  if (path == nullptr || path[0] == '\0')
    return EINVAL;
  return actions_add(actions, 1, fd, -1, oflag, mode, path);
}

int spawn_actions_addclose(SpawnFileActions *actions, int fd) {
  return actions_add(actions, 2, fd, -1, 0, 0, nullptr);
}

int spawn_actions_adddup2(SpawnFileActions *actions, int fd, int newfd) {
  if (newfd < 0 || newfd >= MAX_FDS)
    return EBADF;
  return actions_add(actions, 3, fd, newfd, 0, 0, nullptr);
}

int spawn_actions_addchdir(SpawnFileActions *actions, const char *path) {
  if (path == nullptr || path[0] == '\0')
    return EINVAL;
  // fd field is unused for chdir; store 0 to pass the range check.
  return actions_add(actions, 4, 0, -1, 0, 0, path);
}

// --- spawn descriptor -----------------------------------------------------
// Binary format (all integers little-endian, native):
//   char magic[4] = "WSP1"
//   u32 parent_pid
//   str cwd            (u32 length + bytes, no NUL; empty = inherit)
//   u32 env_count, then env_count str "KEY=value"
//   u32 fd_count, then per fd:
//     i32 target, u32 kind, i32 flags, i64 offset, u32 port, str path
// kind: 0=close, 1=null (/dev/null), 2=debug out, 3=file (reopen
// path with flags, seek to offset unless append), 4=pipe proxy
// (path = proxy file base; port unused),
// 5=directory (reopen path as dir fd), 6=dup of an already
// installed child fd (port = source target; shares the open
// file description, which is what 2>&1 means)

[[maybe_unused]] constexpr uint32_t DESC_CLOSE = 0;
[[maybe_unused]] constexpr uint32_t DESC_NULL = 1;
[[maybe_unused]] constexpr uint32_t DESC_DEBUG = 2;
[[maybe_unused]] constexpr uint32_t DESC_FILE = 3;
[[maybe_unused]] constexpr uint32_t DESC_TCP = 4;
[[maybe_unused]] constexpr uint32_t DESC_DIR = 5;
[[maybe_unused]] constexpr uint32_t DESC_DUP_OF = 6;
[[maybe_unused]] constexpr uint32_t DESC_CONSOLE = 7; // port = codepage

struct DescFd {
  int32_t target;
  uint32_t kind;
  int32_t flags;
  int64_t offset;
  uint32_t port;
  char *path; // owned or nullptr
  int32_t src_tag = 0; // parent source fd + 1, 0 = none; not serialised
};

struct ByteBuf {
  unsigned char *data = nullptr;
  size_t len = 0;
  size_t cap = 0;
  bool oom = false;

  bool append(const void *src, size_t n) {
    if (oom)
      return false;
    if (len + n > cap) {
      size_t next = cap == 0 ? 512 : cap * 2;
      while (next < len + n)
        next *= 2;
      auto *grown = static_cast<unsigned char *>(heap_alloc(next));
      if (grown == nullptr) {
        oom = true;
        return false;
      }
      if (data != nullptr) {
        inline_memcpy(grown, data, len);
        heap_free(data);
      }
      data = grown;
      cap = next;
    }
    inline_memcpy(data + len, src, n);
    len += n;
    return true;
  }
  bool u32(uint32_t v) { return append(&v, sizeof(v)); }
  bool i32(int32_t v) { return append(&v, sizeof(v)); }
  bool i64(int64_t v) { return append(&v, sizeof(v)); }
  bool str(const char *s) {
    uint32_t n = s == nullptr ? 0 : static_cast<uint32_t>(str_len(s));
    return u32(n) && (n == 0 || append(s, n));
  }
};

struct ByteReader {
  const unsigned char *data;
  size_t len;
  size_t pos = 0;
  bool ok = true;

  bool take(void *dst, size_t n) {
    if (!ok || pos + n > len) {
      ok = false;
      return false;
    }
    inline_memcpy(dst, data + pos, n);
    pos += n;
    return true;
  }
  uint32_t u32() {
    uint32_t v = 0;
    take(&v, sizeof(v));
    return v;
  }
  int32_t i32() {
    int32_t v = 0;
    take(&v, sizeof(v));
    return v;
  }
  int64_t i64() {
    int64_t v = 0;
    take(&v, sizeof(v));
    return v;
  }
  // Fresh NUL-terminated copy, or nullptr on malformed input.
  char *str() {
    uint32_t n = u32();
    if (!ok || n > 1024 * 1024)
      return nullptr;
    auto *out = static_cast<char *>(heap_alloc(n + 1));
    if (out == nullptr) {
      ok = false;
      return nullptr;
    }
    if (n > 0 && !take(out, n)) {
      heap_free(out);
      return nullptr;
    }
    out[n] = '\0';
    return out;
  }
};

// Child state resolved from the spawn extension (complete.h)
// plus identity inheritance, serialised at the descriptor tail
// after the pgid/sid fields.  Older child readers stop before
// it; the magic/version lets this reader tell "absent" (old
// parent: identity stays zero) from "present".
struct DescriptorExt {
  int32_t ruid = 0, euid = 0, rgid = 0, egid = 0;
  int32_t groups[32] = {0};
  uint32_t group_count = 1;
  const char *chroot = nullptr;     // resolved real path or nullptr
  const char *cwd_visible = nullptr; // cwd inside chroot, when set
  uint32_t async_mask = 0;
  const __wince_pre_exec_action *pre_exec = nullptr;
  uint32_t pre_exec_count = 0;
};

namespace {

// Write the descriptor to a fresh temp file; returns its resolved
// path (caller frees) or nullptr with *error set.
int32_t parent_pid_for_child();
char *write_descriptor(const char *spawn_cwd, char *const *envp,
                       const DescFd *fds, size_t fd_count,
                       int32_t child_pid, int32_t child_pgid,
                       int32_t child_sid, const DescriptorExt &ext,
                       char *const *argv, int *error) {
  ByteBuf buf;
  buf.append("WSP1", 4);
  buf.u32(static_cast<uint32_t>(parent_pid_for_child()));
  buf.u32(static_cast<uint32_t>(child_pid));
  buf.str(spawn_cwd);
  uint32_t env_count = 0;
  if (envp != nullptr)
    while (envp[env_count] != nullptr)
      ++env_count;
  buf.u32(env_count);
  for (uint32_t i = 0; i < env_count; ++i)
    buf.str(envp[i]);
  buf.u32(static_cast<uint32_t>(fd_count));
  for (size_t i = 0; i < fd_count; ++i) {
    buf.i32(fds[i].target);
    buf.u32(fds[i].kind);
    buf.i32(fds[i].flags);
    buf.i64(fds[i].offset);
    buf.u32(fds[i].port);
    buf.str(fds[i].path);
  }
  // Trailing fields (older readers stop after the fd entries):
  // the child's process group and session, then the parent's,
  // so getpgid(getppid()) / getsid(getppid()) can answer.
  buf.i32(child_pgid);
  buf.i32(child_sid);
  buf.i32(proc_self_pgid());
  buf.i32(proc_self_sid());
  // Extension tail (see DescriptorExt): virtual identity,
  // chroot, async-pipe mask, pre-exec actions.
  buf.append("WSPX", 4);
  buf.u32(1); // version
  buf.i32(ext.ruid);
  buf.i32(ext.euid);
  buf.i32(ext.rgid);
  buf.i32(ext.egid);
  buf.u32(ext.group_count);
  for (uint32_t i = 0; i < ext.group_count; ++i)
    buf.i32(ext.groups[i]);
  buf.str(ext.chroot);
  buf.str(ext.cwd_visible);
  buf.u32(ext.async_mask);
  buf.u32(ext.pre_exec_count);
  for (uint32_t i = 0; i < ext.pre_exec_count; ++i) {
    const __wince_pre_exec_action &action = ext.pre_exec[i];
    buf.u32(action.type);
    buf.i32(action.a);
    buf.i32(action.b);
    buf.str(action.s);
    buf.u32(action.group_count);
    for (uint32_t j = 0; j < action.group_count; ++j)
      buf.i32(action.groups[j]);
  }
  // Trailing v2 blob (older readers stop above): virtual
  // identity / rlimits / affinity / prctl from the Partial
  // layer, when linked.
  if (__wince_partial_desc_write != nullptr) {
    int need = __wince_partial_desc_write(nullptr, 0);
    if (need > 0 && need < 65536) {
      auto *blob = static_cast<unsigned char *>(heap_alloc(need));
      if (blob != nullptr &&
          __wince_partial_desc_write(blob, need) == need) {
        buf.append("WSP2", 4);
        buf.u32(static_cast<uint32_t>(need));
        buf.append(blob, static_cast<size_t>(need));
      }
      heap_free(blob);
    }
  }
  // Trailing argv record (WSP3): the exact argv proc_spawn
  // was given, so the child can record it in
  // __wince_program_argv before main and daemon() can
  // re-execute with the original arguments instead of
  // argv[0] only.  Older readers stop before it.
  {
    uint32_t argc = 0;
    if (argv != nullptr)
      while (argv[argc] != nullptr && argc < 1024)
        ++argc;
    buf.append("WSP3", 4);
    buf.u32(argc);
    for (uint32_t i = 0; i < argc; ++i)
      buf.str(argv[i]);
  }
  if (buf.oom) {
    heap_free(buf.data);
    *error = ENOMEM;
    return nullptr;
  }

  // Directory: the OS temp path when available, else the cwd.
  char temp_dir[512];
  temp_dir[0] = '\0';
  {
    WCHAR wide_temp[256];
    DWORD got = ::GetTempPathW(256, wide_temp);
    if (got > 0 && got < 256) {
      __wince_utf16_to_utf8(temp_dir, sizeof(temp_dir), wide_temp);
      for (char *p = temp_dir; *p != '\0'; ++p)
        if (*p == '\\')
          *p = '/';
      size_t n = str_len(temp_dir);
      while (n > 1 && temp_dir[n - 1] == '/')
        temp_dir[--n] = '\0';
    }
  }
  const char *dir = temp_dir[0] != '\0' ? temp_dir : cwd();

  static volatile int32_t desc_seq = 0;
  for (int attempt = 0; attempt < 64; ++attempt) {
    int32_t seq = ::InterlockedIncrement(&desc_seq);
    char name[64];
    // ".wince-spawn-<tick>-<seq>.tmp" without printf.
    const char *prefix = ".wince-spawn-";
    size_t pos = 0;
    for (const char *p = prefix; *p != '\0'; ++p)
      name[pos++] = *p;
    uint32_t numbers[2] = {::GetTickCount(), static_cast<uint32_t>(seq)};
    for (int k = 0; k < 2; ++k) {
      char digits[12];
      int nd = 0;
      uint32_t v = numbers[k];
      do {
        digits[nd++] = static_cast<char>('0' + v % 10);
        v /= 10;
      } while (v != 0);
      while (nd > 0)
        name[pos++] = digits[--nd];
      name[pos++] = k == 0 ? '-' : '.';
    }
    const char *suffix = "tmp";
    for (const char *p = suffix; *p != '\0'; ++p)
      name[pos++] = *p;
    name[pos] = '\0';

    char *path = path_join(dir, name);
    if (path == nullptr) {
      heap_free(buf.data);
      *error = ENOMEM;
      return nullptr;
    }
    auto fd = fd_open_flags(AT_FDCWD_VALUE, path,
                            O_WRONLY_V | O_CREAT_V | O_EXCL_V);
    if (!fd.has_value()) {
      heap_free(path);
      continue; // name collision or unwritable dir: retry/fall through
    }
    size_t done = 0;
    int write_error = 0;
    while (done < buf.len) {
      IoResult r = fd_write(fd.value(), buf.data + done, buf.len - done);
      if (r.error != 0 || r.value == 0) {
        write_error = r.error != 0 ? r.error : EIO;
        break;
      }
      done += r.value;
    }
    fd_close(fd.value());
    heap_free(buf.data);
    if (write_error != 0) {
      unlink_resolved(path);
      heap_free(path);
      *error = write_error;
      return nullptr;
    }
    return path;
  }
  heap_free(buf.data);
  *error = EIO;
  return nullptr;
}

// The pid a spawned child should report as its parent: our own
// synthetic identity, allocated from the device-wide registry
// when this process was launcher-started.
int32_t parent_pid_for_child() {
  return spawn_parent_pid_override != 0 ? spawn_parent_pid_override
                                        : ensure_self_pid();
}

// Describe one parent fd as a descriptor entry for `target`.
// Returns 0 or an errno value.  Socket fds start their proxy here
// (the proxy thread then waits in accept() until the child runs).
int describe_fd(int src, int32_t target, DescFd *out) {
  wince_trace("describe", src, target);
  out->target = target;
  out->flags = 0;
  out->offset = 0;
  out->port = 0;
  out->path = nullptr;
  switch (fd_kind(src)) {
  case FdKind::FREE:
  case FdKind::RESERVED: // claimed by a concurrent open, not yet an fd
    return EBADF;
  case FdKind::NULL_IN:
    out->kind = DESC_NULL;
    return 0;
  case FdKind::NULL_DEV: {
    // Carry the device path so /dev/urandom etc. survive spawn.
    out->kind = DESC_NULL;
    const char *path = fd_path(src);
    if (path != nullptr) {
      char *visible = visible_path_dup(path);
      out->path = visible;
    }
    return 0;
  }
  case FdKind::EXT:
    // epoll/eventfd/... descriptions cannot be inherited.
    return ENOSYS;
  case FdKind::DEBUG_OUT:
    out->kind = DESC_DEBUG;
    return 0;
  case FdKind::DIR: {
    const char *path = fd_path(src);
    if (path == nullptr)
      return EBADF;
    out->kind = DESC_DIR;
    out->path = str_dup(path);
    return out->path != nullptr ? 0 : ENOMEM;
  }
  case FdKind::FILE: {
    const char *path = fd_path(src);
    if (path == nullptr)
      return EBADF;
    auto flags = fd_flags(src);
    out->kind = DESC_FILE;
    out->flags = flags.has_value() ? flags.value() : O_RDWR_V;
    // Reopening must not repeat creation/truncation.
    out->flags &= ~(O_CREAT_V | O_EXCL_V | O_TRUNC_V);
    // The child reopens the path; carry the offset unless append
    // mode makes it irrelevant.  Sharing is by path, not by open
    // file description: parent and child offsets then diverge,
    // which is the documented limit of file stdio redirection.
    if ((out->flags & O_APPEND_V) == 0) {
      auto pos = fd_seek(src, 0, 1 /* SEEK_CUR */);
      if (pos.has_value())
        out->offset = pos.value();
    }
    out->path = str_dup(path);
    return out->path != nullptr ? 0 : ENOMEM;
  }
  case FdKind::PIPE_FILE: {
    // Already a proxy end (we are a spawned child): the
    // grandchild shares the same proxy files.
    const char *path = fd_path(src);
    if (path == nullptr)
      return EBADF;
    out->kind = DESC_TCP;
    // port=1: inherited AF_UNIX end (see SOCKET below).
    out->port = fd_pipe_unix(src) ? 1 : 0;
    out->path = str_dup(path);
    return out->path != nullptr ? 0 : ENOMEM;
  }
  case FdKind::VIRTUAL_CONSOLE: {
    out->kind = DESC_CONSOLE;
    uint32_t cp = 65001;
    __wince_console_get_codepage(src, &cp);
    out->port = cp;
    return 0;
  }
  case FdKind::SOCKET: {
    char *base = nullptr;
    int rc = start_pipe_proxy(src, target, &base);
    if (rc != 0)
      return rc;
    out->kind = DESC_TCP;
    out->path = base;
    // Tell the socket layer this end now also lives in the
    // child: ancillary data on the connection must broker
    // over the proxy base, not queue in this process where
    // the child can never claim it.  port=1 carries the
    // AF_UNIX marking into the child's descriptor.
    auto sock = fd_socket(src);
    if (sock.has_value() && __wince_socket_proxy_started != nullptr &&
        __wince_socket_proxy_started(sock.value(), base) == 1)
      out->port = 1;
    return 0;
  }
  }
  return EBADF;
}

// Quote one command-line token with the inverse of the crt argv
// splitter's rules.  Appends to `buf` (UTF-8; converted later).
// mode is the spawn extension's quote_mode: 0=default (quote
// when needed), 1=always, 2=never (verbatim), 3=backslash-escape
// space/tab/quote/backslash with no surrounding quotes (for
// foreign parsers; our crt splitter does not unescape, so the
// child argv then differs -- the caller's stated choice).
bool append_quoted(ByteBuf *buf, const char *token, int mode = 0) {
  if (mode == 2)
    return buf->append(token, str_len(token));
  if (mode == 3) {
    if (token[0] == '\0')
      return buf->append("\"\"", 2);
    for (const char *p = token; *p != '\0'; ++p) {
      if (*p == ' ' || *p == '\t' || *p == '"' || *p == '\\')
        buf->append("\\", 1);
      buf->append(p, 1);
    }
    return !buf->oom;
  }
  bool quote = mode == 1 || token[0] == '\0';
  for (const char *p = token; *p != '\0'; ++p)
    if (*p == ' ' || *p == '\t' || *p == '"')
      quote = true;
  if (!quote)
    return buf->append(token, str_len(token));
  if (!buf->append("\"", 1))
    return false;
  size_t backslashes = 0;
  for (const char *p = token; *p != '\0'; ++p) {
    if (*p == '\\') {
      ++backslashes;
      continue;
    }
    if (*p == '"') {
      for (size_t i = 0; i < backslashes * 2 + 1; ++i)
        buf->append("\\", 1);
      buf->append("\"", 1);
    } else {
      for (size_t i = 0; i < backslashes; ++i)
        buf->append("\\", 1);
      buf->append(p, 1);
    }
    backslashes = 0;
  }
  for (size_t i = 0; i < backslashes * 2; ++i)
    buf->append("\\", 1);
  return buf->append("\"", 1);
}

// Find the program to run.  Returns a resolved absolute path
// (caller frees) or nullptr with *error set (ENOENT when absent).
char *resolve_program(const char *path, const char *spawn_cwd,
                      char *const *envp, bool search_path, int *error) {
  // Candidate with optional ".exe" completion, as CreateProcess
  // itself would apply; checking existence ourselves is what lets
  // spawn return ENOENT directly instead of a generic failure.
  auto try_candidate = [error](char *resolved) -> char * {
    if (resolved == nullptr)
      return nullptr;
    bool is_dir = false;
    if (file_exists_resolved(resolved, &is_dir)) {
      if (is_dir) {
        heap_free(resolved);
        *error = EACCES;
        return nullptr;
      }
      return resolved;
    }
    // No extension in the final component: try ".exe".
    const char *base = resolved;
    for (const char *p = resolved; *p != '\0'; ++p)
      if (*p == '/')
        base = p + 1;
    bool has_dot = false;
    for (const char *p = base; *p != '\0'; ++p)
      if (*p == '.')
        has_dot = true;
    if (!has_dot) {
      char *with_exe = path_join(resolved, ""); // placeholder, replaced below
      heap_free(with_exe);
      size_t n = str_len(resolved);
      with_exe = static_cast<char *>(heap_alloc(n + 5));
      if (with_exe != nullptr) {
        inline_memcpy(with_exe, resolved, n);
        inline_memcpy(with_exe + n, ".exe", 5);
        if (file_exists_resolved(with_exe, &is_dir) && !is_dir) {
          heap_free(resolved);
          return with_exe;
        }
        heap_free(with_exe);
      }
    }
    heap_free(resolved);
    *error = ENOENT;
    return nullptr;
  };

  if (!search_path || has_separator(path)) {
    int resolve_error = 0;
    char *resolved = resolve_against(spawn_cwd, path, &resolve_error);
    if (resolved == nullptr) {
      *error = resolve_error;
      return nullptr;
    }
    return try_candidate(resolved);
  }

  // posix_spawnp search: PATH from envp when given, then the spawn
  // cwd, then this executable's directory.  An empty PATH element
  // means the cwd, per POSIX.
  const char *path_env = nullptr;
  if (envp != nullptr) {
    for (size_t i = 0; envp[i] != nullptr; ++i)
      if (str_has_prefix(envp[i], "PATH="))
        path_env = envp[i] + 5;
  }
  if (path_env == nullptr && envp == nullptr)
    path_env = getenv("PATH");
  if (path_env != nullptr) {
    const char *p = path_env;
    for (;;) {
      const char *sep = p;
      while (*sep != '\0' && *sep != ':' && *sep != ';')
        ++sep;
      size_t len = static_cast<size_t>(sep - p);
      char dir_buf[512];
      if (len < sizeof(dir_buf)) {
        inline_memcpy(dir_buf, p, len);
        dir_buf[len] = '\0';
        const char *dir = len == 0 ? spawn_cwd : dir_buf;
        int resolve_error = 0;
        char *joined = path_join(dir, path);
        char *resolved =
            joined != nullptr ? resolve_against(spawn_cwd, joined,
                                                &resolve_error)
                              : nullptr;
        heap_free(joined);
        if (resolved != nullptr) {
          char *found = try_candidate(resolved);
          if (found != nullptr)
            return found;
          if (*error == EACCES)
            return nullptr;
        }
      }
      if (*sep == '\0')
        break;
      p = sep + 1;
    }
  }
  {
    int resolve_error = 0;
    char *resolved = resolve_against(spawn_cwd, path, &resolve_error);
    if (resolved != nullptr) {
      char *found = try_candidate(resolved);
      if (found != nullptr)
        return found;
      if (*error == EACCES)
        return nullptr;
    }
  }
  {
    int exec_error = 0;
    const char *exe = proc_executable_path(&exec_error);
    if (exe != nullptr) {
      const char *slash = nullptr;
      for (const char *p = exe; *p != '\0'; ++p)
        if (*p == '/')
          slash = p;
      if (slash != nullptr && slash != exe) {
        char dir_buf[512];
        size_t len = static_cast<size_t>(slash - exe);
        if (len < sizeof(dir_buf)) {
          inline_memcpy(dir_buf, exe, len);
          dir_buf[len] = '\0';
          char *joined = path_join(dir_buf, path);
          if (joined != nullptr) {
            char *found = try_candidate(joined);
            if (found != nullptr)
              return found;
          }
        }
      }
    }
  }
  *error = ENOENT;
  return nullptr;
}

} // namespace

namespace {

// Create a fresh async-pipe base (temp files, no proxy thread:
// both ends are PIPE_FILE fds, parent reversed).  Returns the
// heap base or nullptr.
char *make_async_pipe_base() {
  char dir_buf[512];
  const char *dir = proxy_temp_dir(dir_buf, sizeof(dir_buf));
  static volatile int32_t async_seq = 0;
  for (int attempt = 0; attempt < 64; ++attempt) {
    int32_t seq = ::InterlockedIncrement(&async_seq);
    char name[64];
    size_t pos = 0;
    const char *prefix = ".wince-async-";
    for (const char *q = prefix; *q != '\0'; ++q)
      name[pos++] = *q;
    uint32_t numbers[2] = {::GetTickCount(), static_cast<uint32_t>(seq)};
    for (int k = 0; k < 2; ++k) {
      char digits[12];
      int nd = 0;
      uint32_t v = numbers[k];
      do {
        digits[nd++] = static_cast<char>('0' + v % 10);
        v /= 10;
      } while (v != 0);
      while (nd > 0)
        name[pos++] = digits[--nd];
      if (k == 0)
        name[pos++] = '-';
    }
    name[pos] = '\0';
    char *base = path_join(dir, name);
    if (base == nullptr)
      return nullptr;
    char *in_path = proxy_path(base, ".in");
    bool fresh = in_path != nullptr && !proxy_file_exists(in_path);
    heap_free(in_path);
    if (!fresh) {
      heap_free(base);
      continue;
    }
    char *out_path = proxy_path(base, ".out");
    if (out_path != nullptr) {
      proxy_touch(out_path);
      heap_free(out_path);
    }
    in_path = proxy_path(base, ".in");
    if (in_path != nullptr) {
      proxy_touch(in_path);
      heap_free(in_path);
    }
    return base;
  }
  return nullptr;
}

// Lexical normalisation of an absolute path (fold "." and
// "..", clamp at "/"), without touching the fd layer's chroot
// prefix: the pre-exec simulation works in the child's root,
// not the parent's.
char *normalize_abs(const char *path) {
  size_t len = str_len(path);
  char *work = static_cast<char *>(heap_alloc(len + 2));
  if (work == nullptr)
    return nullptr;
  size_t out_len = 0;
  work[out_len++] = '/';
  size_t i = 0;
  while (i < len) {
    while (i < len && (path[i] == '/' || path[i] == '\\'))
      ++i;
    size_t start = i;
    while (i < len && path[i] != '/' && path[i] != '\\')
      ++i;
    size_t comp = i - start;
    if (comp == 0 || (comp == 1 && path[start] == '.'))
      continue;
    if (comp == 2 && path[start] == '.' && path[start + 1] == '.') {
      if (out_len > 1) {
        --out_len;
        while (out_len > 1 && work[out_len - 1] != '/')
          --out_len;
        if (out_len > 1)
          --out_len;
      }
      continue;
    }
    if (out_len > 1)
      work[out_len++] = '/';
    inline_memcpy(work + out_len, path + start, comp);
    out_len += comp;
  }
  work[out_len] = '\0';
  return work;
}

// Resolve the spawn extension + identity inheritance into
// DescriptorExt, validating privilege and pre-exec actions
// against a simulated child identity/root so a doomed spawn
// fails here, in the parent, with an errno -- not silently in
// the child's libc init.  `effective_cwd` is the resolved spawn
// cwd.  Returns 0 or an errno value; chroot_resolved /
// cwd_visible_out are heap strings the caller frees.
int resolve_spawn_ext(const __wince_spawn_ext *ext, int spawn_flags,
                      const char *effective_cwd, DescriptorExt *out,
                      char **chroot_resolved, char **cwd_visible_out) {
  *chroot_resolved = nullptr;
  *cwd_visible_out = nullptr;
  auto has = [ext](uint32_t flag, size_t field_end) {
    return ext != nullptr && (ext->flags & flag) != 0 &&
           ext->size >= field_end;
  };
  // Identity inheritance: r/e from the parent, groups copied.
  out->ruid = complete::identity_ruid();
  out->euid = complete::identity_euid();
  out->rgid = complete::identity_rgid();
  out->egid = complete::identity_egid();
  int groups_rc = complete::identity_getgroups(32, out->groups);
  out->group_count =
      groups_rc > 0 ? static_cast<uint32_t>(groups_rc) : 0;
  if ((spawn_flags & SPAWN_RESETIDS) != 0) {
    out->euid = out->ruid;
    out->egid = out->rgid;
  }
  int32_t parent_euid = complete::identity_euid();
  if (has(WINCE_SPAWN_EXT_UID,
          offsetof(__wince_spawn_ext, uid) + sizeof(int32_t))) {
    if (parent_euid != 0 && ext->uid != complete::identity_ruid() &&
        ext->uid != complete::identity_suid())
      return EPERM;
    out->ruid = out->euid = ext->uid;
  }
  if (has(WINCE_SPAWN_EXT_GID,
          offsetof(__wince_spawn_ext, gid) + sizeof(int32_t))) {
    if (parent_euid != 0 && ext->gid != complete::identity_rgid() &&
        ext->gid != complete::identity_sgid())
      return EPERM;
    out->rgid = out->egid = ext->gid;
  }
  if (has(WINCE_SPAWN_EXT_GROUPS,
          offsetof(__wince_spawn_ext, group_count) + sizeof(uint32_t))) {
    if (parent_euid != 0) {
      // Unprivileged: only a subset of the parent's groups.
      for (uint32_t i = 0; i < ext->group_count; ++i) {
        bool member = ext->groups[i] == complete::identity_egid();
        for (uint32_t j = 0; j < out->group_count && !member; ++j)
          member = out->groups[j] == ext->groups[i];
        if (!member)
          return EPERM;
      }
    }
    for (uint32_t i = 0; i < ext->group_count; ++i)
      out->groups[i] = ext->groups[i];
    out->group_count = ext->group_count;
  }
  if (has(WINCE_SPAWN_EXT_ASYNC_PIPES,
          offsetof(__wince_spawn_ext, async_pipe_mask) + sizeof(uint32_t)))
    out->async_mask = ext->async_pipe_mask;
  // Chroot: privileged and must exist.  A spawn cwd inside the
  // root keeps its visible form; a cwd outside it (the usual
  // Command::chroot case, where no cwd was set inside the new
  // root) re-bases to "/" -- the documented Command chroot
  // semantics (cwd reset to the root), not an error.
  if (has(WINCE_SPAWN_EXT_CHROOT,
          offsetof(__wince_spawn_ext, chroot_path) + sizeof(const char *))) {
    if (parent_euid != 0)
      return EPERM;
    int error = 0;
    char *resolved = resolve_path(ext->chroot_path, &error);
    if (resolved == nullptr)
      return error;
    bool is_dir = false;
    if (!file_exists_resolved(resolved, &is_dir)) {
      heap_free(resolved);
      return ENOENT;
    }
    if (!is_dir) {
      heap_free(resolved);
      return ENOTDIR;
    }
    size_t root_len = str_len(resolved);
    const char *visible = nullptr;
    if (str_eq(effective_cwd, resolved)) {
      visible = "/";
    } else if (root_len == 1 && resolved[0] == '/') {
      visible = effective_cwd;
    } else {
      // The volume is case-insensitive; compare folded.
      bool under = true;
      for (size_t i = 0; i < root_len; ++i) {
        unsigned char a = static_cast<unsigned char>(effective_cwd[i]);
        unsigned char b = static_cast<unsigned char>(resolved[i]);
        if (a >= 'A' && a <= 'Z')
          a = static_cast<unsigned char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z')
          b = static_cast<unsigned char>(b - 'A' + 'a');
        if (a != b)
          under = false;
      }
      visible = (under && effective_cwd[root_len] == '/')
                    ? effective_cwd + root_len
                    : "/";
    }
    *cwd_visible_out = str_dup(visible);
    if (*cwd_visible_out == nullptr) {
      heap_free(resolved);
      return ENOMEM;
    }
    *chroot_resolved = resolved;
    out->chroot = resolved;
    out->cwd_visible = *cwd_visible_out;
  }
  // Pre-exec actions: simulate identity/root/cwd.
  if (has(WINCE_SPAWN_EXT_PRE_EXEC,
          offsetof(__wince_spawn_ext, pre_exec_count) + sizeof(uint32_t))) {
    out->pre_exec = ext->pre_exec;
    out->pre_exec_count = ext->pre_exec_count;
    int32_t sim_ruid = out->ruid, sim_euid = out->euid;
    int32_t sim_rgid = out->rgid, sim_egid = out->egid;
    // Simulated root (real path) and cwd (visible path).
    char *sim_root = str_dup(out->chroot != nullptr ? out->chroot : "/");
    char *sim_cwd = str_dup(out->cwd_visible != nullptr
                                ? out->cwd_visible
                                : effective_cwd);
    if (sim_root == nullptr || sim_cwd == nullptr) {
      heap_free(sim_root);
      heap_free(sim_cwd);
      return ENOMEM;
    }
    int rc = 0;
    for (uint32_t i = 0; i < ext->pre_exec_count && rc == 0; ++i) {
      const __wince_pre_exec_action &action = ext->pre_exec[i];
      switch (action.type) {
      case WINCE_PRE_EXEC_SETUID:
        if (sim_euid != 0 && action.a != sim_ruid && action.a != sim_euid)
          rc = EPERM;
        else
          sim_ruid = sim_euid = action.a;
        break;
      case WINCE_PRE_EXEC_SETGID:
        if (sim_euid != 0 && action.a != sim_rgid && action.a != sim_egid)
          rc = EPERM;
        else
          sim_rgid = sim_egid = action.a;
        break;
      case WINCE_PRE_EXEC_SETGROUPS:
        if (sim_euid != 0)
          rc = EPERM;
        break;
      case WINCE_PRE_EXEC_CHROOT: {
        if (sim_euid != 0) {
          rc = EPERM;
          break;
        }
        // Resolve inside the simulated root/cwd, check, then
        // the simulated root moves and cwd resets to "/".
        int error = 0;
        char *joined = nullptr;
        if (action.s[0] == '/') {
          joined = path_join(sim_root, action.s + 1);
        } else {
          char *base = path_join(sim_root, sim_cwd[0] == '/' &&
                                                    sim_cwd[1] != '\0'
                                                ? sim_cwd + 1
                                                : sim_cwd);
          joined = base != nullptr ? path_join(base, action.s) : nullptr;
          heap_free(base);
        }
        (void)error;
        char *resolved =
            joined != nullptr ? normalize_abs(joined) : nullptr;
        heap_free(joined);
        if (resolved == nullptr) {
          rc = ENOMEM;
          break;
        }
        bool is_dir = false;
        if (!file_exists_resolved(resolved, &is_dir))
          rc = ENOENT;
        else if (!is_dir)
          rc = ENOTDIR;
        else {
          heap_free(sim_root);
          sim_root = resolved;
          resolved = nullptr;
          heap_free(sim_cwd);
          sim_cwd = str_dup("/");
          if (sim_cwd == nullptr)
            rc = ENOMEM;
        }
        heap_free(resolved);
        break;
      }
      case WINCE_PRE_EXEC_CHDIR: {
        int error = 0;
        (void)error;
        char *visible = nullptr;
        if (action.s[0] == '/') {
          visible = normalize_abs(action.s);
        } else {
          char *joined = path_join(sim_cwd, action.s);
          visible = joined != nullptr ? normalize_abs(joined) : nullptr;
          heap_free(joined);
        }
        if (visible == nullptr) {
          rc = ENOMEM;
          break;
        }
        char *real = str_eq(sim_root, "/")
                         ? str_dup(visible)
                         : path_join(sim_root, visible[0] == '/' &&
                                                       visible[1] != '\0'
                                                   ? visible + 1
                                                   : visible);
        bool is_dir = false;
        if (real == nullptr)
          rc = ENOMEM;
        else if (!file_exists_resolved(real, &is_dir))
          rc = ENOENT;
        else if (!is_dir)
          rc = ENOTDIR;
        else {
          heap_free(sim_cwd);
          sim_cwd = visible;
          visible = nullptr;
        }
        heap_free(real);
        heap_free(visible);
        break;
      }
      case WINCE_PRE_EXEC_SETENV: {
        bool has_eq = false;
        for (const char *q = action.s; *q != '\0'; ++q)
          if (*q == '=' && q != action.s)
            has_eq = true;
        if (!has_eq)
          rc = EINVAL;
        break;
      }
      default:
        break; // shape already validated by the setter
      }
    }
    heap_free(sim_root);
    heap_free(sim_cwd);
    if (rc != 0)
      return rc;
  }
  return 0;
}

} // namespace

void proc_set_next_spawn_override(const SpawnOverride *override) {
  if (override == nullptr) {
    next_spawn_override_set = false;
    return;
  }
  next_spawn_override = *override;
  next_spawn_override_set = true;
}

int proc_spawn(int32_t *pid_out, const char *path,
               const SpawnFileActions *actions, const SpawnAttr *attr,
               char *const *argv, char *const *envp, bool search_path) {
  wince_trace("spawn-begin", 0, 0);
  SpawnOverride override{};
  bool have_override = next_spawn_override_set;
  if (have_override) {
    override = next_spawn_override;
    next_spawn_override_set = false;
  }
  if (__wince_partial_check_nproc != nullptr) {
    lock_registry();
    int child_count = 0;
    for (int i = 0; i < MAX_CHILDREN; ++i)
      if (children[i].pid != 0)
        ++child_count;
    unlock_registry();
    int limit_rc = __wince_partial_check_nproc(child_count);
    if (limit_rc != 0)
      return limit_rc;
  }
  if (path == nullptr || path[0] == '\0')
    return EINVAL;
  if (actions != nullptr && actions->magic != ACTIONS_MAGIC)
    return EINVAL;

  int flags = attr != nullptr ? attr->flags : 0;
  if ((flags & (SPAWN_SETSCHEDPARAM | SPAWN_SETSCHEDULER)) != 0)
    return ENOSYS; // no scheduler parameters
  if ((flags & SPAWN_SETPGROUP) != 0 && attr->pgroup < 0)
    return EINVAL;
  if ((flags & SPAWN_SETSID) != 0 && (flags & SPAWN_SETPGROUP) != 0)
    return EINVAL; // a new session already implies a new group
  // RESETIDS: child euid/egid become the parent's real ids
  // (virtual identity, complete.cpp); an explicit ext uid/gid
  // overrides it.  SETSIGDEF/SETSIGMASK: the child starts with
  // default dispositions and an empty mask by construction.
  // USEVFORK: a hint, accepted.  SETSID and SETPGROUP are
  // resolved once the child pid is allocated.
  sweep_detached();
  const __wince_spawn_ext *user_ext =
      __wince_posix_spawnattr_get_ext(attr);
  if (user_ext != nullptr &&
      __wince_posix_spawnattr_set_ext(
          const_cast<SpawnAttr *>(attr), user_ext) != 0)
    return libc_errno != 0 ? libc_errno : EINVAL;
  // Merge the Rust-contract side state (show window / desktop /
  // chroot / per-argument quoting) with the caller's spawn ext.
  // The merged copy is what the rest of proc_spawn reads; the
  // caller's struct is only written back for async_pipe_parent_fd.
  SpawnAttrSideSnapshot side;
  int side_rc = spawnattr_side_snapshot(attr, &side);
  if (side_rc != 0)
    return side_rc;
  struct SideGuard {
    SpawnAttrSideSnapshot *snap;
    ~SideGuard() { spawnattr_side_snapshot_free(snap); }
  } side_guard{&side};
  __wince_spawn_ext merged_ext{};
  const __wince_spawn_ext *ext = nullptr;
  {
    auto user_has = [user_ext](uint32_t flag, size_t field_end) {
      return user_ext != nullptr && (user_ext->flags & flag) != 0 &&
             user_ext->size >= field_end;
    };
    if (side.has_show_window &&
        user_has(WINCE_SPAWN_EXT_SHOW_WINDOW,
                 offsetof(__wince_spawn_ext, show_window) +
                     sizeof(int32_t)))
      return EINVAL; // set through both mechanisms
    if (side.chroot != nullptr &&
        user_has(WINCE_SPAWN_EXT_CHROOT,
                 offsetof(__wince_spawn_ext, chroot_path) +
                     sizeof(const char *)))
      return EINVAL;
    bool quoting_active = false;
    for (size_t i = 0; i < side.quoting_len; ++i)
      quoting_active = quoting_active || side.quoting[i] != 0;
    if (quoting_active &&
        user_has(WINCE_SPAWN_EXT_RAW_CMDLINE,
                 offsetof(__wince_spawn_ext, raw_command_line) +
                     sizeof(const char *)))
      return EINVAL; // raw command line replaces argv quoting
    if (user_ext != nullptr) {
      size_t copy = user_ext->size < sizeof(merged_ext)
                        ? user_ext->size
                        : sizeof(merged_ext);
      inline_memcpy(&merged_ext, user_ext, copy);
      merged_ext.size = sizeof(merged_ext);
      ext = &merged_ext;
    }
    if (side.has_show_window) {
      merged_ext.size = sizeof(merged_ext);
      merged_ext.flags |= WINCE_SPAWN_EXT_SHOW_WINDOW;
      merged_ext.show_window = side.show_window;
      ext = &merged_ext;
    }
    if (side.chroot != nullptr) {
      merged_ext.size = sizeof(merged_ext);
      merged_ext.flags |= WINCE_SPAWN_EXT_CHROOT;
      merged_ext.chroot_path = side.chroot;
      ext = &merged_ext;
    }
  }
  auto ext_has = [ext](uint32_t flag, size_t field_end) {
    return ext != nullptr && (ext->flags & flag) != 0 &&
           ext->size >= field_end;
  };
  if (ext_has(WINCE_SPAWN_EXT_ASYNC_PIPES,
              offsetof(__wince_spawn_ext, async_pipe_parent_fd) +
                  sizeof(int32_t) * 3))
    for (int i = 0; i < 3; ++i) {
      merged_ext.async_pipe_parent_fd[i] = -1;
      if (user_ext != nullptr)
        const_cast<__wince_spawn_ext *>(user_ext)
            ->async_pipe_parent_fd[i] = -1;
    }


  // Evaluate file actions in order against a virtual fd map.
  // Entries describe what the child should have; inherited std fds
  // with no action need no descriptor entry at all.
  constexpr size_t MAX_DESC_FDS = 64;
  DescFd desc_fds[MAX_DESC_FDS];
  size_t desc_count = 0;
  char *spawn_cwd = nullptr; // resolved, owned
  int result = 0;

  auto desc_set = [&](DescFd entry) -> int {
    for (size_t i = 0; i < desc_count; ++i) {
      if (desc_fds[i].target == entry.target) {
        heap_free(desc_fds[i].path);
        for (size_t j = i + 1; j < desc_count; ++j)
          desc_fds[j - 1] = desc_fds[j];
        --desc_count;
        break;
      }
    }
    if (desc_count >= MAX_DESC_FDS) {
      heap_free(entry.path);
      return EMFILE;
    }
    desc_fds[desc_count++] = entry;
    return 0;
  };
  auto desc_find = [&](int32_t target) -> DescFd * {
    for (size_t i = 0; i < desc_count; ++i)
      if (desc_fds[i].target == target)
        return &desc_fds[i];
    return nullptr;
  };

  if (actions != nullptr) {
    for (SpawnFileAction *node = actions->head; node != nullptr && result == 0;
         node = node->next) {
      const char *base = spawn_cwd != nullptr ? spawn_cwd : cwd();
      switch (node->type) {
      case 4: { // chdir
        int error = 0;
        char *resolved = resolve_against(base, node->path, &error);
        if (resolved == nullptr) {
          result = error;
          break;
        }
        bool is_dir = false;
        if (!file_exists_resolved(resolved, &is_dir)) {
          heap_free(resolved);
          result = ENOENT;
          break;
        }
        if (!is_dir) {
          heap_free(resolved);
          result = ENOTDIR;
          break;
        }
        heap_free(spawn_cwd);
        spawn_cwd = resolved;
        break;
      }
      case 1: { // open
        int error = 0;
        char *resolved = resolve_against(base, node->path, &error);
        if (resolved == nullptr) {
          result = error;
          break;
        }
        // Validate (and for O_CREAT/O_TRUNC, perform) the open in
        // the parent so a failing addopen fails the spawn itself,
        // as POSIX requires, instead of silently in the child.
        // /dev/null and directories need no such check beyond
        // existence, handled by the descriptor kinds below.
        bool is_dev = str_eq(resolved, "/dev/null") ||
                      str_eq(resolved, "/dev/zero");
        if (!is_dev) {
          auto probe = fd_open_flags(AT_FDCWD_VALUE, resolved, node->oflag);
          if (!probe.has_value()) {
            result = probe.error();
            heap_free(resolved);
            break;
          }
          fd_close(probe.value());
        }
        DescFd entry{};
        entry.target = node->fd;
        // Creation/truncation already happened above.
        entry.flags = node->oflag & ~(O_CREAT_V | O_EXCL_V | O_TRUNC_V);
        entry.offset = 0;
        entry.port = 0;
        entry.path = resolved;
        entry.kind = (node->oflag & O_DIRECTORY_V) != 0 ? DESC_DIR
                     : str_eq(resolved, "/dev/null") ||
                               str_eq(resolved, "/dev/zero")
                           ? DESC_NULL
                           : DESC_FILE;
        result = desc_set(entry);
        break;
      }
      case 2: { // close
        DescFd entry{};
        entry.target = node->fd;
        entry.kind = DESC_CLOSE;
        entry.flags = 0;
        entry.offset = 0;
        entry.port = 0;
        entry.path = nullptr;
        result = desc_set(entry);
        break;
      }
      case 3: { // dup2
        if (node->fd == node->newfd) {
          // No-op if the fd is open (in the parent or virtually).
          if (desc_find(node->fd) == nullptr && !fd_is_open(node->fd))
            result = EBADF;
          break;
        }
        DescFd *virtual_src = desc_find(node->fd);
        if (virtual_src != nullptr) {
          if (virtual_src->kind == DESC_CLOSE) {
            result = EBADF;
            break;
          }
          // Share the child's open file description instead of
          // describing the source twice: a second proxy over the
          // same pipe (stdout+stderr on one pipe, 2>&1) or a
          // second open of the same file would split data and
          // offsets that POSIX keeps shared.
          DescFd entry{};
          entry.target = node->newfd;
          entry.kind = DESC_DUP_OF;
          entry.flags = 0;
          entry.offset = 0;
          entry.port = static_cast<uint32_t>(node->fd);
          entry.path = nullptr;
          result = desc_set(entry);
          break;
        }
        DescFd *same_src = nullptr;
        for (size_t i = 0; i < desc_count; ++i)
          if (desc_fds[i].kind != DESC_CLOSE &&
              desc_fds[i].kind != DESC_DUP_OF &&
              desc_fds[i].src_tag == node->fd + 1)
            same_src = &desc_fds[i];
        if (same_src != nullptr) {
          DescFd entry{};
          entry.target = node->newfd;
          entry.kind = DESC_DUP_OF;
          entry.flags = 0;
          entry.offset = 0;
          entry.port = static_cast<uint32_t>(same_src->target);
          entry.path = nullptr;
          result = desc_set(entry);
          break;
        }
        DescFd entry{};
        result = describe_fd(node->fd, node->newfd, &entry);
        if (result == 0) {
          // Tag the entry with its source fd (not serialised)
          // so a second dup2 of the same source shares it.
          entry.src_tag = node->fd + 1;
          result = desc_set(entry);
        }
        break;
      }
      default:
        result = EINVAL;
        break;
      }
    }
  }

  const char *effective_cwd = spawn_cwd != nullptr ? spawn_cwd : cwd();
  char *program = nullptr;
  char *descriptor_path = nullptr;
  if (result == 0) {
    int error = 0;
    program = resolve_program(path, effective_cwd, envp, search_path, &error);
    if (program == nullptr)
      result = error; // ENOENT direct, per the std contract
  }

  // The descriptor is always written.  Identity (own pid, pgid,
  // sid, parent), the inherited cwd and the inherited
  // environment are part of every spawn's semantics, not only of
  // spawns that happen to carry file actions or a non-empty
  // envp: without it a plain posix_spawn child reported
  // getpid() == getppid() == 1 and started in "/" with an empty
  // environment regardless of the parent.  A foreign executable
  // sees the descriptor trailer argument; that was already true
  // whenever env/cwd/fd actions were present (system/popen
  // always), and consistent identity for our own children is
  // the semantics being implemented here.
  // envp == nullptr inherits the caller's environment (POSIX);
  // an empty envp means an empty environment.
  char *const *effective_envp = envp;
  if (effective_envp == nullptr && environ != nullptr)
    effective_envp = environ;
  const char *descriptor_cwd =
      spawn_cwd != nullptr ? spawn_cwd : cwd();
  // Pre-allocate the synthetic pid from the device-wide registry
  // so the descriptor can tell the child its own identity.  A
  // failed spawn burns the number; pids are never reused while
  // registered, and burning preserves that.
  int32_t child_pid = 0;
  if (result == 0)
    child_pid = have_override && override.use_child_pid
                    ? override.child_pid
                    : allocate_synthetic_pid();
  int32_t child_pgid = proc_self_pgid();
  int32_t child_sid = proc_self_sid();
  if (have_override && override.use_pgid_sid) {
    child_pgid = override.pgid;
    child_sid = override.sid;
  }
  spawn_parent_pid_override =
      have_override && override.use_parent_pid ? override.parent_pid : 0;
  if ((flags & SPAWN_SETSID) != 0) {
    child_pgid = child_pid;
    child_sid = child_pid;
  } else if ((flags & SPAWN_SETPGROUP) != 0) {
    child_pgid = attr->pgroup != 0 ? attr->pgroup : child_pid;
  }
  DescriptorExt desc_ext;
  char *chroot_resolved = nullptr;
  char *cwd_visible = nullptr;
  char *async_bases[3] = {nullptr, nullptr, nullptr};
  int async_parent_fds[3] = {-1, -1, -1};
  auto cleanup_async = [&]() {
    for (int i = 0; i < 3; ++i) {
      if (async_parent_fds[i] >= 0)
        fd_close(async_parent_fds[i]);
      async_parent_fds[i] = -1;
      delete_pipe_base(async_bases[i]);
      async_bases[i] = nullptr;
    }
  };
  if (result == 0)
    result = resolve_spawn_ext(ext, flags, effective_cwd, &desc_ext,
                               &chroot_resolved, &cwd_visible);
  if (result == 0 && desc_ext.async_mask != 0) {
    for (int i = 0; i < 3 && result == 0; ++i) {
      if ((desc_ext.async_mask & (1u << i)) == 0)
        continue;
      if (desc_find(i) != nullptr) {
        result = EINVAL; // file action already owns this std fd
        break;
      }
      char *base = make_async_pipe_base();
      if (base == nullptr) {
        result = ENOMEM;
        break;
      }
      async_bases[i] = base;
      auto parent_fd = fd_alloc_pipe_file_ex(base, true, i != 0, i == 0);
      if (!parent_fd.has_value()) {
        result = parent_fd.error();
        break;
      }
      async_parent_fds[i] = parent_fd.value();
      DescFd entry{};
      entry.target = i;
      entry.kind = DESC_TCP;
      entry.flags = i == 0 ? O_RDONLY_V : O_WRONLY_V;
      entry.path = str_dup(base);
      if (entry.path == nullptr) {
        result = ENOMEM;
        break;
      }
      result = desc_set(entry);
    }
    if (result != 0)
      cleanup_async();
  }
  if (result == 0) {
    int error = 0;
    descriptor_path = write_descriptor(descriptor_cwd, effective_envp,
                                       desc_fds, desc_count, child_pid,
                                       child_pgid, child_sid, desc_ext,
                                       argv, &error);
    if (descriptor_path == nullptr)
      result = error;
  }
  heap_free(chroot_resolved);
  heap_free(cwd_visible);
  // Keep the pipe-proxy bases so the child process handle
  // can be attached to their proxies after CreateProcess.
  char *proxy_bases[MAX_DESC_FDS];
  size_t proxy_base_count = 0;
  for (size_t i = 0; i < desc_count; ++i)
    if (desc_fds[i].kind == DESC_TCP && desc_fds[i].path != nullptr &&
        !(desc_fds[i].target >= 0 && desc_fds[i].target < 3 &&
          (desc_ext.async_mask & (1u << desc_fds[i].target)) != 0 &&
          async_bases[desc_fds[i].target] != nullptr &&
          str_eq(desc_fds[i].path, async_bases[desc_fds[i].target])))
      proxy_bases[proxy_base_count++] = str_dup(desc_fds[i].path);
  auto free_proxy_bases = [&]() {
    for (size_t i = 0; i < proxy_base_count; ++i)
      heap_free(proxy_bases[i]);
    proxy_base_count = 0;
  };
  for (size_t i = 0; i < desc_count; ++i)
    heap_free(desc_fds[i].path);

  if (result != 0) {
    cleanup_async();
    free_proxy_bases();
    heap_free(program);
    heap_free(spawn_cwd);
    if (descriptor_path != nullptr) {
      unlink_resolved(descriptor_path);
      heap_free(descriptor_path);
    }
    return result;
  }

  // Command line: argv[1..] quoted (or the ext raw command
  // line verbatim), plus the descriptor trailer.
  ByteBuf cmd;
  if (ext_has(WINCE_SPAWN_EXT_RAW_CMDLINE,
              offsetof(__wince_spawn_ext, raw_command_line) +
                  sizeof(const char *))) {
    cmd.append(ext->raw_command_line, str_len(ext->raw_command_line));
  } else if (argv != nullptr) {
    int quote_mode =
        ext_has(WINCE_SPAWN_EXT_QUOTE_MODE,
                offsetof(__wince_spawn_ext, quote_mode) + sizeof(int32_t))
            ? ext->quote_mode
            : 0;
    for (size_t i = 1; argv[i] != nullptr; ++i) {
      if (cmd.len > 0)
        cmd.append(" ", 1);
      // Per-argument Rust modes override the ext global mode for
      // the arguments they cover: 0 normal, 1 raw, 2 force quotes
      // (append_quoted modes 0, 2, 1 respectively).  Index 0 is
      // the program, which travels as CreateProcessW's module
      // name, not in this command line.
      int mode = quote_mode;
      if (i < side.quoting_len) {
        if (side.quoting[i] == 1)
          mode = 2;
        else if (side.quoting[i] == 2)
          mode = 1;
        else if (side.quoting[i] == 0)
          mode = 0;
      }
      append_quoted(&cmd, argv[i], mode);
    }
  }
  if (descriptor_path != nullptr) {
    if (cmd.len > 0)
      cmd.append(" ", 1);
    cmd.append("--wince-spawn-desc=", 19);
    append_quoted(&cmd, descriptor_path);
  }
  // Measured on device: command-line length decides child
  // startup wedge (total 61 passes, 62 wedges, 63 wedges,
  // 64 passes).  Pad with trailing spaces, which argv
  // splitting ignores, to a multiple of 4.
  // The length that matters is the UTF-16 command line handed
  // to CreateProcessW, so pad by UTF-16 units, not UTF-8
  // bytes: with a non-ASCII argument (a Japanese path is
  // 3 bytes -> 1 unit per character) byte-length padding
  // leaves the wide length on a wedging residue -- for
  // アプリ, byte length % 4 == 0 but wide length % 4 == 2,
  // the 62 class -- and the child wedges before main.
  cmd.append("", 1); // NUL, so the unit count can be taken
  if (!cmd.oom) {
    size_t units = __wince_utf8_to_utf16_len(
        reinterpret_cast<const char *>(cmd.data));
    size_t pad = (4 - (units % 4)) % 4;
    if (pad != 0) {
      cmd.len -= 1; // drop the NUL; re-added after the padding
      for (size_t i = 0; i < pad; ++i)
        cmd.append(" ", 1);
      cmd.append("", 1); // NUL
    }
  }
  if (cmd.oom) {
    heap_free(cmd.data);
    heap_free(program);
    heap_free(spawn_cwd);
    if (descriptor_path != nullptr) {
      unlink_resolved(descriptor_path);
      heap_free(descriptor_path);
    }
    free_proxy_bases();
    cleanup_async();
    return ENOMEM;
  }

  int error = 0;
  WCHAR *program_wide = resolved_to_utf16(program, &error);
  size_t cmd_units = __wince_utf8_to_utf16_len(
      reinterpret_cast<const char *>(cmd.data));
  auto *cmd_wide =
      static_cast<WCHAR *>(heap_alloc((cmd_units + 1) * sizeof(WCHAR)));
  if (program_wide == nullptr || cmd_wide == nullptr) {
    heap_free(program_wide);
    heap_free(cmd_wide);
    heap_free(cmd.data);
    heap_free(program);
    heap_free(spawn_cwd);
    if (descriptor_path != nullptr) {
      unlink_resolved(descriptor_path);
      heap_free(descriptor_path);
    }
    free_proxy_bases();
    cleanup_async();
    return ENOMEM;
  }
  __wince_utf8_to_utf16(cmd_wide, cmd_units + 1,
                        reinterpret_cast<const char *>(cmd.data));
  heap_free(cmd.data);

  WINCE_STARTUPINFO startup{};
  startup.cb = sizeof(startup);
  if (ext_has(WINCE_SPAWN_EXT_SHOW_WINDOW,
              offsetof(__wince_spawn_ext, show_window) + sizeof(int32_t))) {
    startup.flags |= 0x1; // STARTF_USESHOWWINDOW
    startup.show_window = static_cast<uint16_t>(ext->show_window);
  }
  WINCE_PROCESS_INFORMATION info{};
  // lpCurrentDirectory must be nullptr: this CE build rejects any
  // non-null value with ERROR_INVALID_PARAMETER (measured on
  // device, both "\\" and a real directory).  The child's cwd
  // travels in the spawn descriptor instead and is applied by
  // libc init before main, which is where cwd exists on WinCE.
  // Native creation flags recorded by
  // __wince_posix_spawnattr_set_creation_flags in reserved1[0]
  // (the 32-byte SpawnAttr contract has room there).  They go to
  // CreateProcessW verbatim; a flag the device does not support
  // fails the spawn instead of being silently dropped.
  DWORD creation_flags =
      attr != nullptr
          ? static_cast<DWORD>(
                reinterpret_cast<uintptr_t>(attr->reserved1[0]))
          : 0;
  wince_trace("create-begin", child_pid, 0);
  BOOL created = ::CreateProcessW(program_wide, cmd_wide, nullptr, nullptr,
                                0, creation_flags, nullptr, nullptr,
                                &startup, &info);
  wince_trace("create-end", child_pid, created ? 1 : 0);
  DWORD create_error = created ? 0 : ::GetLastError();
  heap_free(program_wide);
  heap_free(cmd_wide);
  heap_free(program);
  heap_free(spawn_cwd);
  if (!created) {
    if (descriptor_path != nullptr) {
      unlink_resolved(descriptor_path);
      heap_free(descriptor_path);
    }
    int translated = errno_from_win32(create_error);
    // A program that vanished between the existence check and
    // CreateProcess is still ENOENT to the caller.
    free_proxy_bases();
    cleanup_async();
    return translated != 0 ? translated : EIO;
  }

  if (have_override && override.detach) {
    // Daemon helper: not waitable by this parent.
    ::CloseHandle(info.process);
    ::CloseHandle(info.thread);
    if (descriptor_path != nullptr)
      heap_free(descriptor_path);
    free_proxy_bases();
    wince_trace("spawn-detached", child_pid, 0);
    if (pid_out != nullptr)
      *pid_out = child_pid;
    return 0;
  }
  lock_registry();
  Child *slot = nullptr;
  for (int i = 0; i < MAX_CHILDREN; ++i)
    if (children[i].pid == 0) {
      slot = &children[i];
      break;
    }
  if (slot == nullptr) {
    unlock_registry();
    ::TerminateProcess(info.process, 127);
    ::CloseHandle(info.process);
    ::CloseHandle(info.thread);
    if (descriptor_path != nullptr) {
      unlink_resolved(descriptor_path);
      heap_free(descriptor_path);
    }
    free_proxy_bases();
    cleanup_async();
    return EAGAIN;
  }
  int32_t pid = child_pid;
  slot->pid = pid;
  slot->process = info.process;
  slot->thread = info.thread;
  slot->killed_sig = 0;
  slot->descriptor = descriptor_path;
  slot->pgid = child_pgid;
  slot->sid = child_sid;
  slot->native_pid = info.process_id;
  for (int i = 0; i < 3; ++i) {
    slot->async_bases[i] = async_bases[i];
    async_bases[i] = nullptr;
  }
  if (proxy_base_count > 0) {
    slot->proxy_bases = static_cast<char **>(
        heap_alloc(proxy_base_count * sizeof(char *)));
    if (slot->proxy_bases != nullptr) {
      for (size_t i = 0; i < proxy_base_count; ++i)
        slot->proxy_bases[i] = proxy_bases[i];
      slot->proxy_base_count = proxy_base_count;
      proxy_base_count = 0; // ownership moved; free_proxy_bases no-op
    }
  }
  slot->start_tick = ::GetTickCount();
  unlock_registry();

  wince_trace("attach-begin", pid, 0);
  for (size_t i = 0; i < proxy_base_count; ++i)
    attach_child_to_proxy(proxy_bases[i], info.process);
  wince_trace("attach-end", pid, 0);
  free_proxy_bases();
  if (user_ext != nullptr &&
      ext_has(WINCE_SPAWN_EXT_ASYNC_PIPES,
              offsetof(__wince_spawn_ext, async_pipe_parent_fd) +
                  sizeof(int32_t) * 3))
    for (int i = 0; i < 3; ++i)
      const_cast<__wince_spawn_ext *>(user_ext)
          ->async_pipe_parent_fd[i] = async_parent_fds[i];
  wince_trace("spawn-created", pid, 0);
  if (pid_out != nullptr)
    *pid_out = pid;
  return 0;
}

// --- waitpid --------------------------------------------------------------

namespace {

bool child_exited(Child *child, DWORD *exit_code) {
  DWORD wait_rc = ::WaitForSingleObject(child->process, 0);
  if (wait_rc != WAIT_OBJECT_0)
    return false;
  DWORD code = 0;
  if (!::GetExitCodeProcess(child->process, &code))
    code = 127;
  *exit_code = code;
  return true;
}

} // namespace

int32_t proc_waitpid(int32_t pid, int *status, int options, int *error) {
  wince_trace("wait-begin", pid, options);
  sweep_detached();
  int32_t wait_polls = 0;
  constexpr int WNOHANG_V = 1;
  constexpr int WUNTRACED_V = 2;
  constexpr int WCONTINUED_V = 8;
  if ((options & ~(WNOHANG_V | WUNTRACED_V | WCONTINUED_V)) != 0) {
    *error = EINVAL;
    return -1;
  }
  // pid > 0: that child.  pid == -1: any child.  pid == 0:
  // children in the caller's process group.  pid < -1: children
  // in group -pid.
  int32_t wanted_pid = pid > 0 ? pid : 0;
  int32_t wanted_pgid =
      pid == 0 ? proc_self_pgid() : (pid < -1 ? -pid : 0);

  for (;;) {
    lock_registry();
    bool any_match = false;
    for (int i = 0; i < MAX_CHILDREN; ++i) {
      Child *child = &children[i];
      if (child->pid == 0)
        continue;
      if (wanted_pid != 0 && child->pid != wanted_pid)
        continue;
      if (wanted_pgid != 0 && child->pgid != wanted_pgid)
        continue;
      any_match = true;
    }
    if (!any_match) {
      unlock_registry();
      *error = ECHILD;
      return -1;
    }
    Child *exited = nullptr;
    DWORD exit_code = 0;
    for (int i = 0; i < MAX_CHILDREN; ++i) {
      Child *child = &children[i];
      if (child->pid == 0)
        continue;
      if (wanted_pid != 0 && child->pid != wanted_pid)
        continue;
      if (wanted_pgid != 0 && child->pgid != wanted_pgid)
        continue;
      if (child_exited(child, &exit_code)) {
        exited = child;
        break;
      }
    }
    if (exited != nullptr) {
      int32_t reaped_pid = exited->pid;
      int encoded = exited->killed_sig != 0
                        ? exited->killed_sig
                        : static_cast<int>(
                          ((exit_code & 0xffu) != 0
                               ? (exit_code & 0xffu)
                               : (exit_code != 0 ? 0xffu : 0u))
                          << 8);
      detach_child_from_proxies(exited->process);
      ::CloseHandle(exited->process);
      ::CloseHandle(exited->thread);
      if (exited->descriptor != nullptr) {
        // The child deletes it after applying; remove leftovers
        // from a child that never applied it (foreign exe).
        unlink_resolved(exited->descriptor);
        heap_free(exited->descriptor);
      }
      native_exits[native_exit_next].pid = reaped_pid;
      native_exits[native_exit_next].code = exit_code;
      native_exit_next = (native_exit_next + 1) % 64;
      exited->pid = 0;
      exited->process = nullptr;
      exited->thread = nullptr;
      exited->killed_sig = 0;
      exited->descriptor = nullptr;
      exited->pgid = 0;
      exited->sid = 0;
      char *async_bases[3] = {exited->async_bases[0], exited->async_bases[1],
                              exited->async_bases[2]};
      char **proxy_bases = exited->proxy_bases;
      size_t proxy_base_count = exited->proxy_base_count;
      uint32_t start_tick = exited->start_tick;
      exited->async_bases[0] = exited->async_bases[1] =
          exited->async_bases[2] = nullptr;
      exited->proxy_bases = nullptr;
      exited->proxy_base_count = 0;
      exited->start_tick = 0;
      unlock_registry();
      for (char *base : async_bases)
        delete_pipe_base(base);
      free_proxy_bases(proxy_bases, proxy_base_count);
      if (__wince_partial_note_child != nullptr)
        __wince_partial_note_child(
            reaped_pid,
            static_cast<int64_t>(::GetTickCount() - start_tick) *
                1000000LL,
            encoded);
      wince_trace("wait-reap", reaped_pid,
                  static_cast<int32_t>(exit_code));
      drain_proxy_fd_closes();
      if (status != nullptr)
        *status = encoded;
      return reaped_pid;
    }
    unlock_registry();
    // Job-control events (WUNTRACED/WCONTINUED): a stopped or
    // continued child is reported without reaping it.
    if (((options & WUNTRACED_V) != 0 || (options & WCONTINUED_V) != 0) &&
        __wince_posix2_job_event != nullptr) {
      lock_registry();
      int32_t event_pid = 0;
      int event_status = 0;
      for (int i = 0; i < MAX_CHILDREN; ++i) {
        Child *child = &children[i];
        if (child->pid == 0)
          continue;
        if (wanted_pid != 0 && child->pid != wanted_pid)
          continue;
        if (wanted_pgid != 0 && child->pgid != wanted_pgid)
          continue;
        int sig = 0;
        int event = __wince_posix2_job_event(child->pid, &sig, 0);
        if (event == 1 && (options & WUNTRACED_V) != 0) {
          __wince_posix2_job_event(child->pid, &sig, 1);
          event_pid = child->pid;
          event_status = (sig << 8) | 0x7f; // WIFSTOPPED
          break;
        }
        if (event == 2 && (options & WCONTINUED_V) != 0) {
          __wince_posix2_job_event(child->pid, &sig, 1);
          event_pid = child->pid;
          event_status = 0xffff; // WIFCONTINUED
          break;
        }
      }
      unlock_registry();
      if (event_pid != 0) {
        if (status != nullptr)
          *status = event_status;
        return event_pid;
      }
    }
    if ((options & WNOHANG_V) != 0)
      return 0;
    if ((++wait_polls % 200) == 0)
      wince_trace("wait-poll", pid, wait_polls);
    ::Sleep(5);
  }
}

// --- kill / killpg --------------------------------------------------------

namespace {

[[maybe_unused]] constexpr int SIGKILL_V = 9;
[[maybe_unused]] constexpr int SIGTERM_V = 15;
[[maybe_unused]] constexpr int NSIG_V = 32;

int kill_child(Child *child, int sig) {
  DWORD exit_code = 0;
  if (child_exited(child, &exit_code))
    return 0; // a zombie still exists until reaped; signalling
              // it succeeds and changes nothing, as on POSIX
  if (sig == 0)
    return 0;
  if (sig != SIGKILL_V && sig != SIGTERM_V) {
    // Job control (SIGSTOP/SIGCONT family) and cooperative signal
    // queue for children linking posix2 (broker children always
    // do); -1 means the child has no agent, so the honest ENOSYS
    // for a foreign child stays.
    if (__wince_posix2_job_signal != nullptr) {
      int rc = __wince_posix2_job_signal(child->pid, sig);
      if (rc >= 0)
        return rc;
    }
    return ENOSYS; // no asynchronous delivery mechanism
  }
  if (!::TerminateProcess(child->process,
                          static_cast<DWORD>(128 + sig)))
    return last_errno();
  child->killed_sig = sig;
  return 0;
}

} // namespace

int proc_kill(int32_t pid, int sig) {
  if (sig < 0 || sig >= NSIG_V)
    return EINVAL;
  if (pid == ensure_self_pid()) {
    // Self: synchronous raise() semantics.  SIGKILL/SIGTERM with
    // the default disposition terminate via raise's default action.
    if (sig == 0)
      return 0;
    return raise(sig) == 0 ? 0 : EINVAL;
  }
  if (pid == 0)
    return proc_killpg(0, sig); // caller's process group
  if (pid == -1) {
    // Broadcast: every registered child, then self.
    if (sig != 0 && sig != SIGKILL_V && sig != SIGTERM_V &&
        __wince_posix2_job_signal == nullptr)
      return ENOSYS;
    lock_registry();
    int rc = ESRCH;
    for (int i = 0; i < MAX_CHILDREN; ++i)
      if (children[i].pid != 0 && kill_child(&children[i], sig) == 0)
        rc = 0;
    unlock_registry();
    if (sig == 0)
      return 0;
    int self_rc = raise(sig) == 0 ? 0 : EINVAL;
    return rc == 0 ? 0 : self_rc;
  }
  if (pid < -1)
    return proc_killpg(-pid, sig);
  lock_registry();
  Child *child = find_child(pid);
  int rc = child != nullptr ? kill_child(child, sig) : ESRCH;
  unlock_registry();
  return rc;
}

int proc_killpg(int32_t pgrp, int sig) {
  if (sig < 0 || sig >= NSIG_V)
    return EINVAL;
  if (pgrp < 0)
    return EINVAL;
  if (pgrp == 0)
    pgrp = proc_self_pgid();
  if (sig != 0 && sig != SIGKILL_V && sig != SIGTERM_V &&
      __wince_posix2_job_signal == nullptr) {
    // No asynchronous delivery to children; self delivery via
    // raise() is possible when we are in the group.  A group
    // with no members at all is ESRCH whatever the signal:
    // existence is checked before deliverability.
    if (proc_self_pgid() == pgrp)
      return raise(sig) == 0 ? 0 : EINVAL;
    lock_registry();
    bool any = false;
    for (int i = 0; i < MAX_CHILDREN; ++i)
      if (children[i].pid != 0 && children[i].pgid == pgrp)
        any = true;
    unlock_registry();
    return any ? ENOSYS : ESRCH;
  }
  lock_registry();
  int rc = ESRCH;
  for (int i = 0; i < MAX_CHILDREN; ++i)
    if (children[i].pid != 0 && children[i].pgid == pgrp &&
        kill_child(&children[i], sig) == 0)
      rc = 0;
  unlock_registry();
  if (proc_self_pgid() == pgrp) {
    if (sig == 0)
      return 0;
    // Children first, then self (raise may terminate us).
    int self_rc = raise(sig) == 0 ? 0 : EINVAL;
    return rc == 0 ? 0 : self_rc;
  }
  return rc;
}

int32_t proc_self_pid() { return ensure_self_pid(); }
int32_t proc_self_pgid() { return self_pgid_state; }
int32_t proc_self_sid() { return self_sid_state; }

int32_t proc_getpgid(int32_t pid, int *error) {
  if (pid == 0 || (self_pid_state != 0 && pid == self_pid_state))
    return proc_self_pgid();
  if (pid == parent_pid)
    return parent_pgid_state;
  lock_registry();
  Child *child = find_child(pid);
  int32_t pgid = child != nullptr ? child->pgid : 0;
  unlock_registry();
  if (pgid == 0) {
    *error = ESRCH;
    return -1;
  }
  return pgid;
}

int32_t proc_getsid(int32_t pid, int *error) {
  if (pid == 0 || (self_pid_state != 0 && pid == self_pid_state))
    return proc_self_sid();
  if (pid == parent_pid)
    return parent_sid_state;
  lock_registry();
  Child *child = find_child(pid);
  int32_t sid = child != nullptr ? child->sid : 0;
  unlock_registry();
  if (sid == 0) {
    *error = ESRCH;
    return -1;
  }
  return sid;
}

int proc_setpgid(int32_t pid, int32_t pgid) {
  if (pgid < 0)
    return EINVAL;
  if (pid == 0 || (self_pid_state != 0 && pid == self_pid_state)) {
    if (self_session_leader)
      return EPERM;
    self_pgid_state = pgid != 0 ? pgid : ensure_self_pid();
    return 0;
  }
  lock_registry();
  Child *child = find_child(pid);
  int rc = ESRCH;
  if (child != nullptr) {
    DWORD exit_code = 0;
    if (child_exited(child, &exit_code)) {
      rc = EACCES; // already exec'd/exited: too late to regroup
    } else {
      // The parent registry is authoritative for killpg/wait;
      // the child's own view was fixed by its descriptor.
      child->pgid = pgid != 0 ? pgid : pid;
      rc = 0;
    }
  }
  unlock_registry();
  return rc;
}

int32_t proc_setsid(int *error) {
  int32_t self = ensure_self_pid();
  if (proc_self_pgid() == self) {
    *error = EPERM; // already a process group leader
    return -1;
  }
  self_pgid_state = self;
  self_sid_state = self;
  self_session_leader = true;
  return self;
}

int proc_exited_child_count() {
  lock_registry();
  int n = 0;
  for (int i = 0; i < MAX_CHILDREN; ++i) {
    if (children[i].pid == 0)
      continue;
    DWORD exit_code = 0;
    if (child_exited(&children[i], &exit_code))
      ++n;
  }
  unlock_registry();
  return n;
}

bool proc_child_exited(int32_t pid) {
  lock_registry();
  Child *child = find_child(pid);
  DWORD exit_code = 0;
  bool exited = child != nullptr && child_exited(child, &exit_code);
  unlock_registry();
  return exited;
}

int32_t proc_getppid() { return parent_pid; }

// --- getexecname ----------------------------------------------------------

const char *proc_executable_path(int *error) {
  static char cached[1024];
  static volatile int32_t state = 0;
  if (state == 2)
    return cached[0] != '\0' ? cached : nullptr;
  if (::InterlockedCompareExchange(&state, 1, 0) != 0) {
    while (state != 2)
      ::Sleep(0);
    return cached[0] != '\0' ? cached : nullptr;
  }
  WCHAR wide[512];
  DWORD got = ::GetModuleFileNameW(nullptr, wide, 512);
  if (got == 0 || got >= 512) {
    cached[0] = '\0';
    ::InterlockedExchange(&state, 2);
    *error = EIO;
    return nullptr;
  }
  __wince_utf16_to_utf8(cached, sizeof(cached), wide);
  for (char *p = cached; *p != '\0'; ++p)
    if (*p == '\\')
      *p = '/';
  ::InterlockedExchange(&state, 2);
  return cached;
}

// --- descriptor application (child side) ----------------------------------

void proc_apply_spawn_descriptor(const char *path) {
  if (path == nullptr || path[0] == '\0')
    return;
  auto fd = fd_open_flags(AT_FDCWD_VALUE, path, O_RDONLY_V);
  if (!fd.has_value())
    return;
  // Read the whole file (descriptors are small; cap at 1 MiB).
  size_t cap = 64 * 1024;
  size_t len = 0;
  auto *data = static_cast<unsigned char *>(heap_alloc(cap));
  if (data != nullptr) {
    for (;;) {
      if (len == cap) {
        if (cap >= 1024 * 1024)
          break;
        auto *grown =
            static_cast<unsigned char *>(heap_alloc(cap * 2));
        if (grown == nullptr)
          break;
        inline_memcpy(grown, data, len);
        heap_free(data);
        data = grown;
        cap *= 2;
      }
      IoResult r = fd_read(fd.value(), data + len, cap - len);
      if (r.error != 0 || r.value == 0)
        break;
      len += r.value;
    }
  }
  fd_close(fd.value());
  // Delete before applying: if application crashes the process the
  // descriptor does not linger, and the parent's reap-time cleanup
  // tolerates its absence.
  {
    int error = 0;
    char *resolved = resolve_path(path, &error);
    if (resolved != nullptr) {
      unlink_resolved(resolved);
      heap_free(resolved);
    }
  }
  if (data == nullptr)
    return;

  ByteReader reader{data, len, 0, true};
  char magic[4] = {0, 0, 0, 0};
  reader.take(magic, 4);
  if (!reader.ok || magic[0] != 'W' || magic[1] != 'S' || magic[2] != 'P' ||
      magic[3] != '1') {
    heap_free(data);
    return;
  }
  uint32_t ppid = reader.u32();
  uint32_t own_pid = reader.u32();
  if (ppid != 0)
    parent_pid = static_cast<int32_t>(ppid);
  if (own_pid != 0)
    self_pid_state = static_cast<int32_t>(own_pid);

  char *spawn_cwd = reader.str();
  if (spawn_cwd != nullptr && spawn_cwd[0] != '\0')
    chdir_path(spawn_cwd);
  heap_free(spawn_cwd);

  uint32_t env_count = reader.u32();
  for (uint32_t i = 0; i < env_count && reader.ok; ++i) {
    char *entry = reader.str();
    if (entry == nullptr)
      break;
    // Split KEY=value in place and hand it to setenv.
    char *eq = nullptr;
    for (char *p = entry; *p != '\0'; ++p)
      if (*p == '=') {
        eq = p;
        break;
      }
    if (eq != nullptr && eq != entry) {
      *eq = '\0';
      setenv(entry, eq + 1, 1);
    }
    heap_free(entry);
  }

  uint32_t fd_count = reader.u32();
  for (uint32_t i = 0; i < fd_count && reader.ok; ++i) {
    int32_t target = reader.i32();
    uint32_t kind = reader.u32();
    int32_t flags = reader.i32();
    int64_t offset = reader.i64();
    uint32_t port = reader.u32();
    char *fd_path_str = reader.str();
    wince_trace("desc-fd", target, static_cast<int32_t>(kind));
    if (!reader.ok || target < 0 || target >= MAX_FDS) {
      heap_free(fd_path_str);
      continue;
    }
    switch (kind) {
    case DESC_CLOSE:
      fd_close(target);
      break;
    case DESC_NULL: {
      auto opened = fd_open_flags(
          AT_FDCWD_VALUE,
          fd_path_str != nullptr && fd_path_str[0] != '\0' ? fd_path_str
                                                           : "/dev/null",
          O_RDWR_V);
      if (opened.has_value()) {
        if (opened.value() != target) {
          fd_dup(opened.value(), 0, target);
          fd_close(opened.value());
        }
      }
      break;
    }
    case DESC_DEBUG: {
      auto opened = fd_open_debug();
      if (opened.has_value()) {
        if (opened.value() != target) {
          fd_dup(opened.value(), 0, target);
          fd_close(opened.value());
        }
      }
      break;
    }
    case DESC_FILE:
    case DESC_DIR: {
      if (fd_path_str == nullptr)
        break;
      int open_flags = kind == DESC_DIR ? (O_RDONLY_V | O_DIRECTORY_V)
                                        : flags;
      // The parent already resolved the path; open it as-is.  Do
      // not re-apply O_CREAT/O_EXCL/O_TRUNC from an addopen action
      // twice: the file exists by the time the child runs, and
      // O_EXCL would spuriously fail.  Truncation was the parent's
      // action semantics at spawn time, applied here once.
      open_flags &= ~(O_EXCL_V);
      auto opened = fd_open_flags(AT_FDCWD_VALUE, fd_path_str, open_flags);
      if (opened.has_value()) {
        if (kind == DESC_FILE && (open_flags & O_APPEND_V) == 0 &&
            offset > 0)
          fd_seek(opened.value(), offset, 0 /* SEEK_SET */);
        if (opened.value() != target) {
          fd_dup(opened.value(), 0, target);
          fd_close(opened.value());
        }
      }
      break;
    }
    case DESC_TCP:
      // flags carries async-pipe access (0 = bidirectional
      // pipe-proxy end, the historical form); port=1 marks an
      // inherited connected AF_UNIX socket end.
      install_pipe_proxy_fd(fd_path_str, target, flags, port == 1);
      break;
    case DESC_CONSOLE:
      install_console_fd(target, port);
      break;
    case DESC_DUP_OF:
      // Share the already-installed source description (2>&1,
      // stdout+stderr on one pipe).  Entries apply in
      // file-action order, so the source is in place.
      if (static_cast<int32_t>(port) != target)
        fd_dup(static_cast<int32_t>(port), 0, target);
      break;
    default:
      break;
    }
    heap_free(fd_path_str);
  }
  // Trailing pgid/sid (absent in descriptors from older parents),
  // then the parent's pgid/sid.
  if (reader.ok && reader.pos + 8 <= reader.len) {
    int32_t pgid = reader.i32();
    int32_t sid = reader.i32();
    if (pgid != 0)
      self_pgid_state = pgid;
    if (sid != 0) {
      self_sid_state = sid;
      self_session_leader = sid == self_pid_state;
    }
    if (reader.pos + 8 <= reader.len) {
      int32_t ppgid = reader.i32();
      int32_t psid = reader.i32();
      if (ppgid != 0)
        parent_pgid_state = ppgid;
      if (psid != 0)
        parent_sid_state = psid;
    }
  }
  // Extension tail (DescriptorExt): virtual identity, chroot,
  // pre-exec actions.  Absent in descriptors from older parents
  // (identity then stays zero).  Applied after cwd/env/fds so
  // descriptor paths open in the real filesystem before any
  // chroot; failures here cannot reach the parent (the spawn
  // already succeeded), so the parent validated everything it
  // could and this is best-effort by construction.
  bool wspx_seen = false;
  if (reader.ok && reader.pos + 4 <= reader.len &&
      reader.data[reader.pos] == 'W' && reader.data[reader.pos + 1] == 'S' &&
      reader.data[reader.pos + 2] == 'P' &&
      reader.data[reader.pos + 3] == 'X') {
    reader.pos += 4;
    wspx_seen = true;
    uint32_t version = reader.u32();
    if (version == 1) {
      int32_t ruid = reader.i32();
      int32_t euid = reader.i32();
      int32_t rgid = reader.i32();
      int32_t egid = reader.i32();
      uint32_t group_count = reader.u32();
      int32_t groups[32] = {0};
      if (group_count > 32)
        group_count = 32;
      for (uint32_t i = 0; i < group_count; ++i)
        groups[i] = reader.i32();
      char *chroot = reader.str();
      char *cwd_visible = reader.str();
      reader.u32(); // async mask: informational in the child
      uint32_t pre_exec_count = reader.u32();
      if (reader.ok) {
        complete::identity_install(ruid, euid, rgid, egid, groups,
                                   static_cast<int>(group_count));
        if (chroot != nullptr && chroot[0] != '\0') {
          // chroot_path returns 0 on success (errno otherwise);
          // the visible cwd applies only once the root is set.
          if (chroot_path(chroot) == 0) {
            if (cwd_visible != nullptr && cwd_visible[0] != '\0')
              chdir_path(cwd_visible);
          }
        }
        for (uint32_t i = 0; i < pre_exec_count && reader.ok; ++i) {
          uint32_t type = reader.u32();
          int32_t a = reader.i32();
          int32_t b = reader.i32();
          char *str = reader.str();
          uint32_t action_groups_count = reader.u32();
          int32_t action_groups[32] = {0};
          if (action_groups_count > 32)
            action_groups_count = 32;
          for (uint32_t j = 0; j < action_groups_count; ++j)
            action_groups[j] = reader.i32();
          if (reader.ok) {
            switch (type) {
            case WINCE_PRE_EXEC_CHDIR:
              if (str != nullptr)
                chdir_path(str);
              break;
            case WINCE_PRE_EXEC_CHROOT:
              if (str != nullptr && chroot_path(str) == 0)
                chdir_path("/");
              break;
            case WINCE_PRE_EXEC_SETUID:
              complete::identity_setuid(a);
              break;
            case WINCE_PRE_EXEC_SETGID:
              complete::identity_setgid(a);
              break;
            case WINCE_PRE_EXEC_SETGROUPS:
              complete::identity_setgroups(
                  static_cast<int>(action_groups_count), action_groups);
              break;
            case WINCE_PRE_EXEC_UMASK:
              umask(a);
              break;
            case WINCE_PRE_EXEC_SETENV:
              if (str != nullptr) {
                char *eq = nullptr;
                for (char *q = str; *q != '\0'; ++q)
                  if (*q == '=') {
                    eq = q;
                    break;
                  }
                if (eq != nullptr && eq != str) {
                  *eq = '\0';
                  setenv(str, eq + 1, 1);
                }
              }
              break;
            case WINCE_PRE_EXEC_UNSETENV:
              if (str != nullptr)
                unsetenv(str);
              break;
            case WINCE_PRE_EXEC_CLOSE:
              fd_close(a);
              break;
            case WINCE_PRE_EXEC_DUP2:
              if (a != b)
                fd_dup(a, 0, b);
              break;
            default:
              break;
            }
          }
          heap_free(str);
        }
      }
      heap_free(chroot);
      heap_free(cwd_visible);
    }
  }
  // Trailing sections after WSPX, in write order: WSP2
  // (Partial identity/rlimits blob, when the parent linked
  // that layer) and WSP3 (argv record).  Either may be
  // absent (older parent, or Partial not linked there);
  // unknown sections end the walk.
  while (reader.ok && reader.pos + 8 <= reader.len) {
    char magic2[4] = {0, 0, 0, 0};
    reader.take(magic2, 4);
    if (!reader.ok || magic2[0] != 'W' || magic2[1] != 'S' ||
        magic2[2] != 'P')
      break;
    if (magic2[3] == '2') {
      uint32_t blob_len = reader.u32();
      if (!reader.ok || reader.pos + blob_len > reader.len)
        break;
      if (__wince_partial_desc_apply != nullptr)
        __wince_partial_desc_apply(data + reader.pos,
                                   static_cast<int>(blob_len),
                                   wspx_seen ? 0 : 1);
      reader.pos += blob_len;
    } else if (magic2[3] == '3') {
      uint32_t argc = reader.u32();
      if (!reader.ok || argc > 1024)
        break;
      auto **recorded = static_cast<char **>(
          heap_alloc(sizeof(char *) * (argc + 1)));
      if (recorded == nullptr)
        break;
      uint32_t got = 0;
      for (; got < argc && reader.ok; ++got) {
        recorded[got] = reader.str();
        if (recorded[got] == nullptr)
          break;
      }
      recorded[got] = nullptr;
      if (got == argc && argc > 0)
        __wince_program_argv = recorded;
      else {
        for (uint32_t i = 0; i < got; ++i)
          heap_free(recorded[i]);
        heap_free(recorded);
      }
      break; // WSP3 is the last section
    } else {
      break;
    }
  }
  heap_free(data);
  // Fork-broker children never reach main: the broker loop runs
  // here and exits the process.  Other spawned children start the
  // cooperative debug/job agent so ptrace/job control can reach
  // them.  Both weak: spawn-only programs pull neither in.
  if (__wince_posix2_broker_check != nullptr)
    __wince_posix2_broker_check();
  if (__wince_posix2_agent_start != nullptr)
    __wince_posix2_agent_start();
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

// B5: full native exit code for a child, before or after reap.
// Returns 0 and stores the code, or -1 when unknown.
extern "C" int __wince_child_native_exit_code(int32_t pid, uint32_t *code) {
  using namespace LIBC_NAMESPACE::wince;
  if (code == nullptr) {
    LIBC_NAMESPACE::libc_errno = EINVAL;
    return -1;
  }
  // Detached children record their native code in native_exits
  // when swept; sweep first so an exited detached child reports
  // here too (extra capability vs the rust contract wording,
  // which only promises the code before detach -- see
  // CONTRACTS.md).
  sweep_detached();
  lock_registry();
  Child *child = find_child(pid);
  if (child != nullptr) {
    DWORD exit_code = 0;
    bool exited = child_exited(child, &exit_code);
    unlock_registry();
    if (!exited) {
      LIBC_NAMESPACE::libc_errno = ECHILD;
      return -1;
    }
    *code = exit_code;
    return 0;
  }
  for (auto &entry : native_exits) {
    if (entry.pid == pid) {
      *code = entry.code;
      unlock_registry();
      return 0;
    }
  }
  unlock_registry();
  LIBC_NAMESPACE::libc_errno = ECHILD;
  return -1;
}

// --- os::wince base contracts (pid lookup + creation flags) -------
// Contract: rust/os-wince-report.md 4.1.  Classification:
// pid->handle (2)似ているが違う (synthetic pid over a native
// process handle the spawn registry owns), creation_flags
// (3)仕様分離 (native generation flags exposed through the spawn
// attributes instead of a fork-shaped API).
extern "C" {

// Borrowed process handle for a synthetic pid from the spawn
// registry, or nullptr for an unknown/reaped pid (including this
// process's own pid: no native handle for self is held).  The
// registry owns the handle until waitpid reaps the child; the
// caller must not close it.
void *__wince_pid_to_handle(int32_t pid) {
  using namespace LIBC_NAMESPACE::wince;
  if (pid <= 0)
    return nullptr;
  lock_registry();
  Child *child = find_child(pid);
  void *handle = child != nullptr ? child->process : nullptr;
  unlock_registry();
  return handle;
}

// Detach: transfer ownership of the child's process handle to
// the caller (who must CloseHandle it).  The child leaves the
// registry, so waitpid reports ECHILD for it afterwards --
// that is what detach means.  Descriptor/async-pipe cleanup
// and pipe-proxy death watching still need an internal handle:
// DuplicateHandle on a process handle wedged the device during
// child startup (see ParentProxy), so the watch handle comes
// from OpenProcess on the native pid, resolved at runtime
// from coredll (no new import).  If OpenProcess is unavailable
// or fails, detach fails with nullptr and the registry is
// untouched.  Unknown/reaped/self pids return nullptr.
void *__wince_pid_detach_handle(int32_t pid) {
  using namespace LIBC_NAMESPACE::wince;
  if (pid <= 0)
    return nullptr;
  sweep_detached();
  using OpenProcessFn = HANDLE (*)(DWORD, BOOL, DWORD);
  static OpenProcessFn open_process = nullptr;
  static volatile int32_t open_process_state = 0;
  if (open_process_state == 0) {
    static const WCHAR coredll[] = {'c', 'o', 'r', 'e', 'd', 'l', 'l', '.',
                                    'd', 'l', 'l', 0};
    HANDLE module = ::GetModuleHandleW(coredll);
    if (module != nullptr)
      open_process = reinterpret_cast<OpenProcessFn>(
          ::GetProcAddressA(module, "OpenProcess"));
    ::InterlockedExchange(&open_process_state, open_process != nullptr ? 1 : 2);
  }
  if (open_process == nullptr)
    return nullptr;
  lock_registry();
  Child *child = find_child(pid);
  if (child == nullptr || child->native_pid == 0) {
    unlock_registry();
    return nullptr;
  }
  // PROCESS_QUERY_INFORMATION | SYNCHRONIZE; CE access masks
  // accept the combined value, and same-access semantics are
  // what WaitForSingleObject/GetExitCodeProcess need.
  HANDLE watch = open_process(0x00100000u | 0x0400u, 0, child->native_pid);
  if (watch == nullptr) {
    unlock_registry();
    return nullptr;
  }
  DetachedChild *entry = nullptr;
  for (auto &candidate : detached_children)
    if (candidate.pid == 0) {
      entry = &candidate;
      break;
    }
  if (entry == nullptr) {
    unlock_registry();
    ::CloseHandle(watch);
    return nullptr;
  }
  HANDLE process = child->process;
  HANDLE thread = child->thread;
  entry->pid = pid;
  entry->watch = watch;
  entry->descriptor = child->descriptor;
  for (int i = 0; i < 3; ++i)
    entry->async_bases[i] = child->async_bases[i];
  entry->proxy_bases = child->proxy_bases;
  entry->proxy_base_count = child->proxy_base_count;
  *child = Child{};
  unlock_registry();
  ::CloseHandle(thread);
  // Pipe proxies watched the transferred handle value; move
  // them to the watch handle before the caller can close it.
  detach_child_from_proxies(process);
  for (size_t i = 0; i < entry->proxy_base_count; ++i)
    attach_child_to_proxy(entry->proxy_bases[i], watch);
  return process;
}

// Record native CREATE_* flags in the spawn attributes (OR is
// the caller's job: std::os::wince::CommandExt accumulates).
// Returns 0 or an errno value, like the other spawnattr setters.
// Bits with no meaning on this device class -- desktop console /
// WOW / job / affinity / protected-process flags -- are refused
// with EINVAL rather than silently dropped; the remaining bits
// are passed to CreateProcessW verbatim at spawn time, where an
// unsupported flag fails the spawn.
int __wince_posix_spawnattr_set_creation_flags(void *attr, uint32_t flags) {
  using namespace LIBC_NAMESPACE::wince;
  if (attr == nullptr)
    return EINVAL;
  constexpr uint32_t UNSUPPORTED =
      0x00000001u /* DEBUG_PROCESS */ |
      0x00000002u /* DEBUG_ONLY_THIS_PROCESS */ |
      0x00000008u /* DETACHED_PROCESS: no console to detach from */ |
      0x00000010u /* CREATE_NEW_CONSOLE */ |
      0x00000200u /* CREATE_NEW_PROCESS_GROUP: pgid is the
                     registry's, see POSIX_SPAWN_SETPGROUP */ |
      0x00000400u /* CREATE_UNICODE_ENVIRONMENT: env travels in
                     the spawn descriptor */ |
      0x00000800u /* CREATE_SEPARATE_WOW_VDM */ |
      0x00001000u /* CREATE_SHARED_WOW_VDM */ |
      0x00002000u /* CREATE_FORCEDOS */ |
      0x00010000u /* INHERIT_PARENT_AFFINITY: single core */ |
      0x00040000u /* CREATE_PROTECTED_PROCESS */ |
      0x00080000u /* EXTENDED_STARTUPINFO_PRESENT: no extended
                     startup info is supplied */ |
      0x00100000u /* PROCESS_MODE_BACKGROUND_BEGIN */ |
      0x00200000u /* PROCESS_MODE_BACKGROUND_END */ |
      0x01000000u /* CREATE_BREAKAWAY_FROM_JOB */ |
      0x02000000u /* CREATE_PRESERVE_CODE_AUTHZ_LEVEL */ |
      0x04000000u /* CREATE_DEFAULT_ERROR_MODE */ |
      0x08000000u /* CREATE_NO_WINDOW: there is no console
                     window to suppress */ |
      0x10000000u /* PROFILE_USER */ |
      0x20000000u /* PROFILE_KERNEL */ |
      0x40000000u /* PROFILE_SERVER */ |
      0x80000000u /* CREATE_IGNORE_SYSTEM_DEFAULT */;
  if ((flags & UNSUPPORTED) != 0)
    return EINVAL;
  auto *spawn_attr = static_cast<SpawnAttr *>(attr);
  spawn_attr->reserved1[0] =
      reinterpret_cast<void *>(static_cast<uintptr_t>(flags));
  return 0;
}


// --- rust spawn-attribute setters (side registry, above) ----------
// All return 0 or an errno value directly.
int __wince_posix_spawnattr_set_show_window(void *attr, uint16_t cmd_show) {
  using namespace LIBC_NAMESPACE::wince;
  if (attr == nullptr || cmd_show > 11)
    return EINVAL;
  lock_registry();
  SpawnAttrSide *side =
      spawnattr_side_get_locked(static_cast<const SpawnAttr *>(attr));
  if (side == nullptr) {
    unlock_registry();
    return ENOMEM;
  }
  side->has_show_window = true;
  side->show_window = cmd_show;
  unlock_registry();
  return 0;
}

int __wince_posix_spawnattr_set_desktop(void *attr, const char *desktop) {
  using namespace LIBC_NAMESPACE::wince;
  if (attr == nullptr || desktop == nullptr)
    return EINVAL;
  // Single desktop on this device class.  The accepted spellings
  // are the empty name and the conventional desktop names; the
  // native name itself is not verified on device (CONTRACTS.md),
  // and any other name is an error rather than a silent spawn on
  // the one desktop that exists.
  if (!str_eq(desktop, "") && !str_eq(desktop, "Default") &&
      !str_eq(desktop, "WinSta0\\Default"))
    return EINVAL;
  lock_registry();
  SpawnAttrSide *side =
      spawnattr_side_get_locked(static_cast<const SpawnAttr *>(attr));
  if (side == nullptr) {
    unlock_registry();
    return ENOMEM;
  }
  side->desktop_set = true;
  unlock_registry();
  return 0;
}

int __wince_posix_spawnattr_set_chroot(void *attr, const char *dir) {
  using namespace LIBC_NAMESPACE::wince;
  if (attr == nullptr || dir == nullptr || dir[0] == '\0')
    return EINVAL;
  int error = 0;
  char *resolved = resolve_path(dir, &error);
  if (resolved == nullptr)
    return error;
  bool is_dir = false;
  if (!file_exists_resolved(resolved, &is_dir)) {
    heap_free(resolved);
    return ENOENT;
  }
  if (!is_dir) {
    heap_free(resolved);
    return ENOTDIR;
  }
  // Store the caller's spelling; resolve_spawn_ext re-resolves
  // (and re-checks privilege / cwd containment) at spawn time.
  heap_free(resolved);
  char *copy = str_dup(dir);
  if (copy == nullptr)
    return ENOMEM;
  lock_registry();
  SpawnAttrSide *side =
      spawnattr_side_get_locked(static_cast<const SpawnAttr *>(attr));
  if (side == nullptr) {
    unlock_registry();
    heap_free(copy);
    return ENOMEM;
  }
  heap_free(side->chroot);
  side->chroot = copy;
  unlock_registry();
  return 0;
}

int __wince_posix_spawnattr_set_arg_quoting(void *attr,
                                            const uint8_t *modes,
                                            size_t len) {
  using namespace LIBC_NAMESPACE::wince;
  if (attr == nullptr || (len > 0 && modes == nullptr) || len > 4096)
    return EINVAL;
  for (size_t i = 0; i < len; ++i)
    if (modes[i] > 2)
      return EINVAL;
  uint8_t *copy = nullptr;
  if (len > 0) {
    copy = static_cast<uint8_t *>(heap_alloc(len));
    if (copy == nullptr)
      return ENOMEM;
    LIBC_NAMESPACE::inline_memcpy(copy, modes, len);
  }
  lock_registry();
  SpawnAttrSide *side =
      spawnattr_side_get_locked(static_cast<const SpawnAttr *>(attr));
  if (side == nullptr) {
    unlock_registry();
    heap_free(copy);
    return ENOMEM;
  }
  heap_free(side->quoting);
  side->quoting = copy;
  side->quoting_len = len;
  unlock_registry();
  return 0;
}

// Remove the spawn descriptor trailer
//   " --wince-spawn-desc=<path>"  (path quoted iff it needed it)
// plus the trailing padding spaces proc_spawn adds to make the
// command-line length a multiple of 4.  Two-call: null/too-small
// out writes nothing and returns the required length incl. NUL.
// A null cmdline is the empty command line (required length 1).
size_t __wince_strip_descriptor_tokens(const uint16_t *cmdline,
                                       uint16_t *out, size_t capacity) {
  if (cmdline == nullptr) {
    if (out != nullptr && capacity >= 1)
      out[0] = 0;
    return 1;
  }
  size_t len = 0;
  while (cmdline[len] != 0)
    ++len;
  size_t end = len;
  while (end > 0 && cmdline[end - 1] == ' ')
    --end;
  // Find the trailer: it is the last token, so scan for the
  // marker and require everything after it to be one token
  // (quoted or unquoted, no unquoted space).
  static const char marker[] = "--wince-spawn-desc=";
  constexpr size_t marker_len = sizeof(marker) - 1;
  size_t cut = end;
  for (size_t i = 0; i + marker_len <= end; ++i) {
    bool match = true;
    for (size_t j = 0; j < marker_len; ++j)
      if (cmdline[i + j] != static_cast<uint16_t>(marker[j])) {
        match = false;
        break;
      }
    if (!match)
      continue;
    // Must start a token: at the start or after a space.
    if (i > 0 && cmdline[i - 1] != ' ')
      continue;
    size_t pos = i + marker_len;
    bool ok = pos < end;
    if (ok && cmdline[pos] == '"') {
      ++pos;
      bool closed = false;
      while (pos < end) {
        if (cmdline[pos] == '\\' && pos + 1 < end) {
          pos += 2;
          continue;
        }
        if (cmdline[pos] == '"') {
          closed = true;
          ++pos;
          break;
        }
        ++pos;
      }
      ok = closed && pos == end;
    } else {
      while (pos < end) {
        if (cmdline[pos] == ' ' || cmdline[pos] == '"') {
          ok = false;
          break;
        }
        ++pos;
      }
      ok = ok && pos == end;
    }
    if (ok) {
      cut = i;
      while (cut > 0 && cmdline[cut - 1] == ' ')
        --cut;
      break;
    }
  }
  size_t required = cut + 1;
  if (out == nullptr || capacity < required)
    return required;
  for (size_t i = 0; i < cut; ++i)
    out[i] = cmdline[i];
  out[cut] = 0;
  return required;
}

// This process's full command line.  GetCommandLineW (@1231,
// direct ordinal import via coredll.def like every entry point in
// api.h; coredll exports are ordinal-only, so there is no name to
// resolve at runtime) returns the arguments only on CE:
// CreateProcessW takes the program name separately and
// proc_spawn above builds the child's command line from argv[1..]
// for exactly that reason, while crt0 synthesises argv[0] from
// the module path.  A launcher-started process with no arguments
// therefore has an empty native string, which is not its command
// line in the form env::args reports.  Compose that form here:
// the module path (quoted when it needs it -- the storage-card
// path contains a space), then the native arguments verbatim
// with the spawn descriptor trailer stripped.  Two-call:
// null/too-small out writes nothing and returns the required
// length incl. NUL.  Returns 0 when the command line cannot be
// obtained, so no caller can mistake failure for an empty
// command line; a successful result is never empty.
size_t __wince_current_command_line(uint16_t *out, size_t capacity) {
  using namespace LIBC_NAMESPACE::wince;
  const uint16_t *native = ::GetCommandLineW();
  if (native == nullptr)
    return 0;
  WCHAR module[512];
  DWORD got = ::GetModuleFileNameW(nullptr, module, 512);
  if (got == 0 || got >= 512)
    return 0;
  // argv[0] in command-line form, written to dst when non-null;
  // returns its length either way.  Quoted iff it contains a
  // space, tab or quote, with backslashes doubled before a quote
  // or the closing quote (the inverse of the crt argv splitter,
  // as append_quoted does for spawned arguments).
  auto emit_argv0 = [&module, got](uint16_t *dst) -> size_t {
    bool quote = false;
    for (DWORD i = 0; i < got; ++i)
      if (module[i] == ' ' || module[i] == '\t' || module[i] == '"')
        quote = true;
    size_t pos = 0;
    auto put = [&dst, &pos](uint16_t c) {
      if (dst != nullptr)
        dst[pos] = c;
      ++pos;
    };
    if (!quote) {
      for (DWORD i = 0; i < got; ++i)
        put(module[i]);
      return pos;
    }
    put('"');
    for (DWORD i = 0; i < got;) {
      size_t backslashes = 0;
      while (i < got && module[i] == '\\') {
        ++backslashes;
        ++i;
      }
      if (i == got || module[i] == '"') {
        for (size_t k = 0; k < 2 * backslashes; ++k)
          put('\\');
        if (i < got) {
          put('\\');
          put('"');
          ++i;
        }
      } else {
        for (size_t k = 0; k < backslashes; ++k)
          put('\\');
        put(module[i]);
        ++i;
      }
    }
    put('"');
    return pos;
  };
  size_t argv0_len = emit_argv0(nullptr);
  size_t args_len =
      __wince_strip_descriptor_tokens(native, nullptr, 0) - 1;
  size_t required = argv0_len + (args_len > 0 ? 1 + args_len : 0) + 1;
  if (out == nullptr || capacity < required)
    return required;
  size_t pos = emit_argv0(out);
  if (args_len > 0) {
    out[pos++] = ' ';
    // Writes the arguments and the terminating NUL.
    __wince_strip_descriptor_tokens(native, out + pos, args_len + 1);
  } else {
    out[pos] = 0;
  }
  return required;
}

} // extern "C"
