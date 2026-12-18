//===-- WinCE POSIX extension layer -------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Emulations for the POSIX surface the device does not have,
// built only from what it does have: loopback sockets (via the
// socket layer's weak hooks), named kernel objects
// (CreateSemaphoreW/CreateMutexW), the path layer's marker files
// and chroot prefix, and polling where no event source exists.
// The rules, per design/posix.md:
//
//  - Nothing pretends.  Where the emulation cannot honour the
//    contract (mlock pinning, pty
//    line discipline, exec keeping the pid), the limit is stated
//    here and in the header, and the call either fails honestly
//    or documents the weaker semantics.
//  - Readiness is computed, not waited on: epoll/inotify/
//    timerfd/signalfd are EXT fds whose readiness is a pure
//    function of current state, checked by select/poll/epoll
//    loops with a short sleep.  That keeps one mechanism for
//    every event source instead of a thread per object.
//  - This object is pulled in only by programs that use it
//    (weak hooks from fd.cpp/socket.cpp), so hello still imports
//    nothing from ws2.dll.

#include "src/__support/OSUtil/wince/ext.h"

#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/complete.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/OSUtil/wince/partial.h"
#include "src/__support/OSUtil/wince/posix.h"
#include "src/__support/OSUtil/wince/process.h"
#include "src/__support/threads/wince/pthread_impl.h"
#include "src/__support/time/wince/clock_impl.h"
#include "src/signal/wince/signal_state.h"
#include "src/unistd/_exit.h"
#include "src/stdlib/environ_internal.h"
#include "src/string/memory_utils/inline_memcpy.h"

#include <stddef.h>
#include <stdint.h>

// Weak hooks into the socket layer (defined in socket.cpp).
extern "C" __attribute__((weak)) int __wince_socket_poll_fd(int fd,
                                                            int events);
// gethostname through a weak alias so ext does not pull ws2 in
// by itself; socket.cpp provides the strong definition.
extern "C" __attribute__((weak)) int __wince_ext_gethostname(char *name,
                                                             int len);
// Virtual-console readiness (complete.cpp), weak like the rest.
extern "C" __attribute__((weak)) int __wince_console_ready_fd(int fd,
                                                              int want);
// posix2 side of the EXT shim (ext_shim.h): ids with a non-zero tag
// belong to posix2_*.cpp and are forwarded there.  Weak, so legacy
// ext users do not pull posix2 in.
extern "C" {
__attribute__((weak)) int64_t __wince_posix2_ext_read(uintptr_t id, void *buf,
                                                      size_t count,
                                                      int nonblock,
                                                      int *error);
__attribute__((weak)) int64_t __wince_posix2_ext_write(uintptr_t id,
                                                       const void *buf,
                                                       size_t count,
                                                       int nonblock,
                                                       int *error);
__attribute__((weak)) int __wince_posix2_ext_close(uintptr_t id);
__attribute__((weak)) int __wince_posix2_ext_ready(uintptr_t id,
                                                   int want_mask);
__attribute__((weak)) void __wince_posix2_fd_closed(int fd);
__attribute__((weak)) int __wince_posix2_job_event(int32_t pid, int *sig_out,
                                                   int consume);
__attribute__((weak)) const char *__wince_posix2_hostname(void);
__attribute__((weak)) int __wince_posix2_set_hostname(const char *name,
                                                       size_t len);
__attribute__((weak)) int __wince_posix2_seccomp_prctl(int option,
                                                       unsigned long arg2,
                                                       unsigned long arg3);
// /proc/self/ns/<type> open (posix2_mount_ns.cpp): fd, -1 with
// *error set, or -2 when the path is not a namespace path.
__attribute__((weak)) int __wince_posix2_namespace_open(const char *resolved,
                                                        int flags,
                                                        int *error);
}

namespace LIBC_NAMESPACE_DECL {
namespace wince {
// Weak so ext does not pull the ws2 socket layer into programs
// that never use sockets (hello must not import ws2).
__attribute__((weak)) int sock_socketpair(int domain, int type,
                                          int protocol, int sv[2]);
namespace ext {
namespace {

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
char *str_dup(const char *s) {
  size_t n = str_len(s);
  auto *out = static_cast<char *>(heap_alloc(n + 1));
  if (out != nullptr)
    inline_memcpy(out, s, n + 1);
  return out;
}
void str_copy(char *dst, const char *src, size_t cap) {
  size_t i = 0;
  while (i + 1 < cap && src[i] != '\0') {
    dst[i] = src[i];
    ++i;
  }
  if (cap > 0)
    dst[i] = '\0';
}

[[maybe_unused]] constexpr int O_NOCTTY_V = 0x100;
[[maybe_unused]] constexpr int AF_UNIX_V = 1;
[[maybe_unused]] constexpr int SOCK_STREAM_V = 1;
[[maybe_unused]] constexpr int SIGALRM_V = 14;
[[maybe_unused]] constexpr int SIGCHLD_V = 17;
[[maybe_unused]] constexpr int SIGKILL_V = 9;

// --- EXT object registry --------------------------------------------
// One table for every EXT fd kind.  Objects are referenced by id
// (the fd table stores it); epoll registrations keep their own
// reference counts through the fd-closed hook.

enum class ExtKind {
  EPOLL,
  EVENTFD,
  TIMERFD,
  SIGNALFD,
  INOTIFY,
  PTY_MASTER,
  PTY_SLAVE,
};

struct EpollReg {
  int fd = -1;
  uint32_t events = 0;
  uint64_t data = 0;
  bool oneshot_done = false;
  bool et_ready = false; // last observed readiness (edge trigger)
  EpollReg *next = nullptr;
};

struct WatchEntry {
  char name[128];
  int64_t size = 0;
  int64_t mtime_sec = 0;
  int32_t mtime_nsec = 0;
  bool is_dir = false;
};

struct Watch {
  int wd = 0;
  char *path = nullptr; // as given (stat_at resolves it)
  uint32_t mask = 0;
  bool exists = false;
  bool is_dir = false;
  int64_t size = 0;
  int64_t mtime_sec = 0;
  int32_t mtime_nsec = 0;
  uint32_t mode = 0;
  WatchEntry *entries = nullptr;
  int entry_count = 0;
  Watch *next = nullptr;
};

struct InEvent {
  int wd;
  uint32_t mask;
  uint32_t cookie;
  char name[128];
};

struct PtyShared {
  int refcount = 0;
  int number = 0;
  TermiosState termios;
  int32_t fg_pgrp = 0;
  bool master_open = false;
  bool slave_open = false;
  int pending_slave_fd = -1; // socketpair end awaiting /dev/pts/N
};

PtyShared *pty_registry[64];
int pty_next_number = 0;

struct ExtObject {
  ExtKind kind;
  bool nonblock = false;
  // epoll
  EpollReg *regs = nullptr;
  // eventfd
  uint64_t counter = 0;
  bool semaphore_mode = false;
  // timerfd
  int clock_id = 0;
  int64_t deadline_ns = 0; // 0 = disarmed (in clock_id time)
  int64_t interval_ns = 0;
  uint64_t expirations = 0;
  // signalfd
  SigSet sigmask{};
  int last_child_count = 0;
  int last_alarm_count = 0;
  // inotify
  Watch *watches = nullptr;
  int next_wd = 1;
  InEvent queue[64];
  int queue_head = 0;
  int queue_count = 0;
  int64_t last_poll_ns = 0;
  // pty
  PtyShared *pty = nullptr;
  int pair_fd = -1; // socketpair end carrying the byte stream
};

[[maybe_unused]] constexpr int MAX_EXT_OBJECTS = 256;
ExtObject *ext_objects[MAX_EXT_OBJECTS];
CRITICAL_SECTION ext_lock;
volatile int32_t ext_lock_state = 0;

void lock_ext() {
  if (ext_lock_state != 2) {
    if (InterlockedCompareExchange(&ext_lock_state, 1, 0) == 0) {
      InitializeCriticalSection(&ext_lock);
      InterlockedExchange(&ext_lock_state, 2);
    } else {
      while (ext_lock_state != 2)
        ::Sleep(1);
    }
  }
  EnterCriticalSection(&ext_lock);
}
void unlock_ext() { LeaveCriticalSection(&ext_lock); }

// Caller holds the lock.
int ext_register(ExtObject *obj) {
  for (int i = 0; i < MAX_EXT_OBJECTS; ++i)
    if (ext_objects[i] == nullptr) {
      ext_objects[i] = obj;
      return i + 1;
    }
  return -1;
}
ExtObject *ext_lookup(int id) {
  if (id <= 0 || id > MAX_EXT_OBJECTS)
    return nullptr;
  return ext_objects[id - 1];
}

ExtObject *ext_new(ExtKind kind, bool nonblock) {
  auto *obj = static_cast<ExtObject *>(heap_alloc(sizeof(ExtObject)));
  if (obj == nullptr)
    return nullptr;
  *obj = ExtObject{};
  obj->kind = kind;
  obj->nonblock = nonblock;
  return obj;
}

// Allocate an EXT fd for obj; on failure frees obj, returns -errno.
int ext_alloc_fd(ExtObject *obj, int flags) {
  lock_ext();
  int id = ext_register(obj);
  unlock_ext();
  if (id < 0) {
    heap_free(obj);
    return -ENOMEM;
  }
  bool readable = true;
  bool writable = obj->kind == ExtKind::EVENTFD ||
                  obj->kind == ExtKind::PTY_MASTER ||
                  obj->kind == ExtKind::PTY_SLAVE;
  auto fd_or = fd_alloc_ext(static_cast<uintptr_t>(id), flags, readable,
                            writable, nullptr);
  if (!fd_or.has_value()) {
    lock_ext();
    ext_objects[id - 1] = nullptr;
    unlock_ext();
    heap_free(obj);
    return -fd_or.error();
  }
  return fd_or.value();
}

ExtObject *ext_of_fd(int fd, ExtKind kind) {
  auto id_or = fd_ext_id(fd);
  if (!id_or.has_value())
    return nullptr;
  int id = static_cast<int>(id_or.value());
  lock_ext();
  ExtObject *obj = ext_lookup(id);
  if (obj != nullptr && obj->kind != kind)
    obj = nullptr;
  unlock_ext();
  return obj;
}

int64_t clock_ns(int clock_id) {
  // CLOCK_REALTIME=0, MONOTONIC=1, PROCESS/THREAD_CPUTIME=2/3,
  // MONOTONIC_RAW=4, REALTIME_COARSE=5, MONOTONIC_COARSE=6,
  // BOOTTIME=7 (Linux numbering, as published).
  return clock_id == 0 || clock_id == 5 ? realtime_ns() : monotonic_ns();
}

// Alarm/itimer delivery state.  Consumers (signalfd/sigwait)
// claim expirations from alarm_count; with no consumer the alarm
// thread raises SIGALRM (handler runs on that thread: stated
// limit of the synchronous signal model).
volatile int32_t alarm_count = 0;
volatile int32_t alarm_consumers = 0;
int64_t alarm_deadline_ns = 0;
int64_t alarm_interval_ns = 0;
HANDLE alarm_thread_handle = nullptr;

DWORD alarm_thread(void *) {
  for (;;) {
    ::Sleep(5);
    lock_ext();
    int64_t deadline = alarm_deadline_ns;
    int64_t interval = alarm_interval_ns;
    bool expired = deadline != 0 && monotonic_ns() >= deadline;
    if (expired) {
      InterlockedExchange(&alarm_count, alarm_count + 1);
      alarm_deadline_ns = interval > 0 ? deadline + interval : 0;
    }
    unlock_ext();
    if (expired && alarm_consumers == 0)
      signal_raise(SIGALRM_V);
  }
}

void ensure_alarm_thread() {
  lock_ext();
  if (alarm_thread_handle == nullptr) {
    DWORD tid = 0;
    alarm_thread_handle =
        ::CreateThread(nullptr, 0, alarm_thread, nullptr, 0, &tid);
  }
  unlock_ext();
}

// Set/replace the alarm; returns seconds remaining on the old one.
unsigned arm_alarm(int64_t delay_ns, int64_t interval_ns) {
  ensure_alarm_thread();
  lock_ext();
  unsigned remaining = 0;
  if (alarm_deadline_ns != 0) {
    int64_t left = alarm_deadline_ns - monotonic_ns();
    remaining = left > 0
                    ? static_cast<unsigned>((left + 999999999LL) / 1000000000LL)
                    : 0;
  }
  alarm_deadline_ns = delay_ns > 0 ? monotonic_ns() + delay_ns : 0;
  alarm_interval_ns = interval_ns;
  unlock_ext();
  return remaining;
}

bool sigset_has(const SigSet &set, int sig) {
  return (set.words[(sig - 1) / 32] & (1ul << ((sig - 1) % 32))) != 0;
}

// Poll for a consumable signal in `set`: alarm expirations,
// exited children (SIGCHLD), and this thread's pending set.
// Returns the signal number (consuming it) or 0.
int poll_consumable_signal(const SigSet &set, int *alarm_seen,
                           int *child_seen) {
  if (sigset_has(set, SIGALRM_V) && alarm_count != *alarm_seen) {
    *alarm_seen = alarm_count;
    return SIGALRM_V;
  }
  if (sigset_has(set, SIGCHLD_V)) {
    int exited = proc_exited_child_count();
    if (exited > 0 && exited != *child_seen) {
      *child_seen = exited;
      return SIGCHLD_V;
    }
  }
  for (int sig = 1; sig < NSIG; ++sig) {
    if (!sigset_has(set, sig))
      continue;
    if (partial::sigqueue_peek(sig))
      return sig; // value taken by sigwaitinfo_impl
    if (sigset_contains(signal_pending, sig)) {
      sigset_remove(signal_pending, sig);
      return sig;
    }
  }
  return 0;
}

} // namespace

// --- identity ---------------------------------------------------------
// Virtual identity, owned by complete.cpp: r/e/s uid/gid plus
// supplementary groups, initially all zero (the single-user
// device), changed by the setuid family under POSIX privilege
// rules and installed in a spawned child from the spawn
// descriptor (virtual uid/gid/groups in __wince_spawn_ext), so
// getuid() in that child reports the spawned identity.  There
// is still no native user behind it; the ids are the compat
// layer's, and file ownership reporting follows the effective
// ids (statx below).

int32_t getuid_impl() { return complete::identity_ruid(); }
int32_t geteuid_impl() { return complete::identity_euid(); }
int32_t getgid_impl() { return complete::identity_rgid(); }
int32_t getegid_impl() { return complete::identity_egid(); }
int setuid_impl(int32_t uid) { return complete::identity_setuid(uid); }
int setgid_impl(int32_t gid) { return complete::identity_setgid(gid); }
int seteuid_impl(int32_t uid) { return complete::identity_seteuid(uid); }
int setegid_impl(int32_t gid) { return complete::identity_setegid(gid); }
int setreuid_impl(int32_t ruid, int32_t euid) {
  return complete::identity_setreuid(ruid, euid);
}
int setregid_impl(int32_t rgid, int32_t egid) {
  return complete::identity_setregid(rgid, egid);
}
int setresuid_impl(int32_t ruid, int32_t euid, int32_t suid) {
  return complete::identity_setresuid(ruid, euid, suid);
}
int setresgid_impl(int32_t rgid, int32_t egid, int32_t sgid) {
  return complete::identity_setresgid(rgid, egid, sgid);
}
int getresuid_impl(int32_t *ruid, int32_t *euid, int32_t *suid) {
  if (ruid != nullptr)
    *ruid = complete::identity_ruid();
  if (euid != nullptr)
    *euid = complete::identity_euid();
  if (suid != nullptr)
    *suid = complete::identity_suid();
  return 0;
}
int getresgid_impl(int32_t *rgid, int32_t *egid, int32_t *sgid) {
  if (rgid != nullptr)
    *rgid = complete::identity_rgid();
  if (egid != nullptr)
    *egid = complete::identity_egid();
  if (sgid != nullptr)
    *sgid = complete::identity_sgid();
  return 0;
}
int getgroups_impl(int size, int32_t *list) {
  int rc = complete::identity_getgroups(size, list);
  // Entrypoint convention here is count-or-errno-positive via
  // the wrapper; identity_getgroups returns -errno.
  return rc;
}
int setgroups_impl(size_t size, const int32_t *list) {
  return complete::identity_setgroups(size, list);
}
int initgroups_impl(const char *user, int32_t group) {
  return complete::identity_initgroups(user, group);
}
int getlogin_r_impl(char *buf, size_t len) {
  if (buf == nullptr)
    return EINVAL;
  if (len < 6)
    return ERANGE;
  str_copy(buf, "wince", len);
  return 0;
}
const char *getlogin_impl() { return "wince"; }

int32_t gettid_impl() { return partial::gettid(); }
int getcpu_impl(unsigned *cpu, unsigned *node) {
  if (cpu != nullptr)
    *cpu = 0;
  if (node != nullptr)
    *node = 0;
  return 0;
}
int sched_getcpu_impl() { return 0; }

int sched_affinity_get(int32_t pid, size_t size, unsigned char *mask) {
  return partial::affinity_get(pid, size, mask);
}
int sched_affinity_set(int32_t pid, size_t size, const unsigned char *mask) {
  return partial::affinity_set(pid, size, mask);
}

unsigned long getauxval_impl(unsigned long type, int *error) {
  return partial::getauxval(type, error);
}
int prctl_impl(int option, unsigned long arg2, unsigned long arg3,
               unsigned long arg4, unsigned long arg5, int *error) {
  // Merged prctl: partial owns name/dumpable/keepcaps/no-new-privs/
  // pdeathsig/timerslack/tid-address/capbset state; posix2 owns real
  // seccomp enforcement when linked.  NO_NEW_PRIVS is recorded in
  // both (partial state is what PR_GET_NO_NEW_PRIVS reports, posix2
  // gates filter installation on it).  Without posix2, partial
  // records the seccomp mode only (stated limit in PARTIAL.md).
  if (option == 21 || option == 22) { // GET/SET_SECCOMP
    if (__wince_posix2_seccomp_prctl != nullptr) {
      int rc = __wince_posix2_seccomp_prctl(option, arg2, arg3);
      if (rc < 0) {
        *error = EINVAL;
        return -1;
      }
      if (option == 22) // keep partial's recorded mode in agreement
        partial::prctl(option, arg2, arg3, arg4, arg5, error);
      return rc;
    }
    return partial::prctl(option, arg2, arg3, arg4, arg5, error);
  }
  if (option == 38 && __wince_posix2_seccomp_prctl != nullptr)
    __wince_posix2_seccomp_prctl(option, arg2, arg3);
  return partial::prctl(option, arg2, arg3, arg4, arg5, error);
}

// --- uname / hostname ---------------------------------------------------

// Fallback UTS hostname for programs that link ext but not
// posix2 (no unshare/setns): sethostname_impl stores here and
// gethostname_impl / the socket layer (via __wince_ext_hostname)
// report it.  When posix2 is linked its mount_ns state is the
// single owner instead, so unshare(CLONE_NEWUTS) separation and
// setns hostname adoption stay consistent; this fallback then
// remains unset.
namespace {
char ext_hostname[65] = {};
bool ext_hostname_set = false;
} // namespace

int sethostname_impl(const char *name, size_t len) {
  if (name == nullptr)
    return EFAULT;
  // The UTS nodename field is 65 bytes (uname), so 64 usable.
  if (len >= sizeof(ext_hostname))
    return ENAMETOOLONG;
  if (__wince_posix2_set_hostname != nullptr)
    return __wince_posix2_set_hostname(name, len);
  for (size_t i = 0; i < len; ++i)
    ext_hostname[i] = name[i];
  ext_hostname[len] = '\0';
  ext_hostname_set = true;
  return 0;
}

int gethostname_impl(char *name, size_t len) {
  if (name == nullptr || len == 0)
    return EINVAL;
  if (__wince_posix2_hostname != nullptr) {
    const char *ns_name = __wince_posix2_hostname();
    if (ns_name != nullptr) {
      if (str_len(ns_name) + 1 > len)
        return ENAMETOOLONG;
      str_copy(name, ns_name, len);
      return 0;
    }
  }
  if (ext_hostname_set) {
    if (str_len(ext_hostname) + 1 > len)
      return ENAMETOOLONG;
    str_copy(name, ext_hostname, len);
    return 0;
  }
  if (__wince_ext_gethostname != nullptr) {
    char tmp[256];
    if (__wince_ext_gethostname(tmp, sizeof(tmp)) == 0) {
      tmp[sizeof(tmp) - 1] = '\0';
      if (str_len(tmp) + 1 > len)
        return ENAMETOOLONG;
      str_copy(name, tmp, len);
      return 0;
    }
  }
  // No socket layer linked (or ws2 unavailable): the device name
  // is not otherwise knowable from coredll alone.
  if (len < 6)
    return ENAMETOOLONG;
  str_copy(name, "wince", len);
  return 0;
}

int uname_impl(UtsName *out) {
  if (out == nullptr)
    return EFAULT;
  str_copy(out->sysname, "Windows CE", sizeof(out->sysname));
  char host[65];
  if (gethostname_impl(host, sizeof(host)) != 0)
    str_copy(host, "wince", sizeof(host));
  str_copy(out->nodename, host, sizeof(out->nodename));
  str_copy(out->release, "6.0", sizeof(out->release));
  str_copy(out->version, "6.0", sizeof(out->version));
  str_copy(out->machine, "armv5tej", sizeof(out->machine));
  return 0;
}

// --- rlimit / rusage / times ---------------------------------------------

int getrlimit_impl(int resource, RLimit *out) {
  return partial::getrlimit(resource, out);
}
int setrlimit_impl(int resource, const RLimit *in) {
  return partial::setrlimit(resource, in);
}
int prlimit_impl(int32_t pid, int resource, const RLimit *in,
                 RLimit *out) {
  return partial::prlimit(pid, resource, in, out);
}
int getrusage_impl(int who, RUsage *out) {
  return partial::getrusage(who, out);
}
int times_impl(int64_t *tms) { return partial::times(tms); }

long sysconf_ext(long name, int *error) {
  // Names the base sysconf does not answer (Linux numbering):
  // _SC_NPROCESSORS_CONF=83, _SC_NPROCESSORS_ONLN=84,
  // _SC_PHYS_PAGES=85, _SC_AVPHYS_PAGES=86, _SC_GETPW_R_SIZE_MAX=70,
  // _SC_GETGR_R_SIZE_MAX=69, _SC_HOST_NAME_MAX=180,
  // _SC_LOGIN_NAME_MAX=71, _SC_TTY_NAME_MAX=72, _SC_SEM_NSEMS_MAX=32,
  // _SC_SEM_VALUE_MAX=33, _SC_MQ_OPEN_MAX=27.
  switch (name) {
  case 83:
  case 84:
    return 1;
  case 85:
  case 86:
    return 16384; // 64 MiB of 4 KiB pages, nominal
  case 69:
  case 70:
    return 1024;
  case 180:
    return 64;
  case 71:
  case 72:
    return 256;
  case 32:
    return 256;
  case 33:
    return 32767;
  default:
    *error = EINVAL;
    return -1;
  }
}

// --- sleeping -------------------------------------------------------------

namespace {
// Sleep in short slices so cancellation and pthread_kill
// delivery happen; returns early only via pthread_exit.
void sleep_ns(int64_t ns) {
  int64_t deadline = monotonic_ns() + ns;
  for (;;) {
    pthread_impl::pthread_testcancel();
    int64_t left = deadline - monotonic_ns();
    if (left <= 0)
      return;
    DWORD ms = static_cast<DWORD>(left / 1000000LL);
    if (ms > 10)
      ms = 10;
    ::Sleep(ms);
  }
}
} // namespace

int clock_nanosleep_impl(int clock_id, int flags, int64_t sec, int32_t nsec,
                         int64_t *remain_sec, int32_t *remain_nsec) {
  if (sec < 0 || nsec < 0 || nsec >= 1000000000)
    return EINVAL;
  if (clock_id < 0 || clock_id > 7)
    return EINVAL;
  int64_t target;
  if (flags & 1) { // TIMER_ABSTIME
    target = sec * 1000000000LL + nsec;
  } else {
    target = clock_ns(clock_id) + sec * 1000000000LL + nsec;
  }
  for (;;) {
    pthread_impl::pthread_testcancel();
    int64_t left = target - clock_ns(clock_id);
    if (left <= 0)
      break;
    int64_t slice = left > 10000000LL ? 10000000LL : left;
    ::Sleep(static_cast<DWORD>(slice / 1000000LL));
  }
  if (remain_sec != nullptr)
    *remain_sec = 0;
  if (remain_nsec != nullptr)
    *remain_nsec = 0;
  return 0;
}

unsigned sleep_impl(unsigned seconds) {
  sleep_ns(static_cast<int64_t>(seconds) * 1000000000LL);
  return 0;
}
int usleep_impl(unsigned usec) {
  sleep_ns(static_cast<int64_t>(usec) * 1000LL);
  return 0;
}

unsigned alarm_impl(unsigned seconds) {
  return arm_alarm(static_cast<int64_t>(seconds) * 1000000000LL, 0);
}

int setitimer_impl(int which, int64_t value_sec, int64_t value_usec,
                   int64_t interval_sec, int64_t interval_usec,
                   int64_t *old_value_sec, int64_t *old_value_usec,
                   int64_t *old_interval_sec, int64_t *old_interval_usec) {
  if (which != 0)
    return EINVAL; // ITIMER_REAL only; VIRTUAL/PROF have no source
  if (value_sec < 0 || value_usec < 0 || value_usec >= 1000000 ||
      interval_sec < 0 || interval_usec < 0 || interval_usec >= 1000000)
    return EINVAL;
  ensure_alarm_thread();
  lock_ext();
  int64_t now = monotonic_ns();
  int64_t old_left = alarm_deadline_ns != 0 ? alarm_deadline_ns - now : 0;
  if (old_left < 0)
    old_left = 0;
  if (old_value_sec != nullptr)
    *old_value_sec = old_left / 1000000000LL;
  if (old_value_usec != nullptr)
    *old_value_usec = (old_left % 1000000000LL) / 1000;
  if (old_interval_sec != nullptr)
    *old_interval_sec = alarm_interval_ns / 1000000000LL;
  if (old_interval_usec != nullptr)
    *old_interval_usec = (alarm_interval_ns % 1000000000LL) / 1000;
  int64_t delay = value_sec * 1000000000LL + value_usec * 1000LL;
  alarm_deadline_ns = delay > 0 ? now + delay : 0;
  alarm_interval_ns = interval_sec * 1000000000LL + interval_usec * 1000LL;
  unlock_ext();
  return 0;
}

int getitimer_impl(int which, int64_t *value_sec, int64_t *value_usec,
                   int64_t *interval_sec, int64_t *interval_usec) {
  if (which != 0)
    return EINVAL;
  lock_ext();
  int64_t left =
      alarm_deadline_ns != 0 ? alarm_deadline_ns - monotonic_ns() : 0;
  if (left < 0)
    left = 0;
  if (value_sec != nullptr)
    *value_sec = left / 1000000000LL;
  if (value_usec != nullptr)
    *value_usec = (left % 1000000000LL) / 1000;
  if (interval_sec != nullptr)
    *interval_sec = alarm_interval_ns / 1000000000LL;
  if (interval_usec != nullptr)
    *interval_usec = (alarm_interval_ns % 1000000000LL) / 1000;
  unlock_ext();
  return 0;
}

// --- sigwait family ---------------------------------------------------------

int sigpending_impl(SigSet *out) {
  if (out == nullptr)
    return EFAULT;
  *out = SigSet{};
  for (int sig = 1; sig < NSIG; ++sig)
    if (sigset_contains(signal_pending, sig) ||
        partial::sigqueue_peek(sig))
      out->words[(sig - 1) / 32] |= 1ul << ((sig - 1) % 32);
  if (alarm_count != 0)
    out->words[(SIGALRM_V - 1) / 32] |= 1ul << ((SIGALRM_V - 1) % 32);
  if (proc_exited_child_count() > 0)
    out->words[(SIGCHLD_V - 1) / 32] |= 1ul << ((SIGCHLD_V - 1) % 32);
  return 0;
}

int sigtimedwait_impl(const SigSet *set, int *sig, int64_t sec, int32_t nsec,
                      bool has_timeout) {
  if (set == nullptr || sig == nullptr)
    return EINVAL;
  if (has_timeout && (sec < 0 || nsec < 0 || nsec >= 1000000000))
    return EINVAL;
  InterlockedExchange(&alarm_consumers, alarm_consumers + 1);
  int alarm_seen = alarm_count;
  int child_seen = proc_exited_child_count();
  // Signals already pending at entry are consumable immediately:
  // back the baselines off so the first poll sees them.
  if (sigset_has(*set, SIGALRM_V) && alarm_count != 0)
    alarm_seen = alarm_count - 1;
  if (sigset_has(*set, SIGCHLD_V) && child_seen > 0)
    child_seen = child_seen - 1;
  int64_t deadline =
      has_timeout ? monotonic_ns() + sec * 1000000000LL + nsec : 0;
  int result = EAGAIN;
  for (;;) {
    int got = poll_consumable_signal(*set, &alarm_seen, &child_seen);
    if (got != 0) {
      *sig = got;
      result = 0;
      break;
    }
    if (has_timeout && monotonic_ns() >= deadline)
      break;
    pthread_impl::pthread_deliver_pending();
    ::Sleep(2);
  }
  InterlockedExchange(&alarm_consumers, alarm_consumers - 1);
  return result;
}

int sigwait_impl(const SigSet *set, int *sig) {
  return sigtimedwait_impl(set, sig, 0, 0, false);
}

int sigsuspend_impl(const SigSet *mask) {
  // Wait for any signal not in mask.  With synchronous delivery
  // the sources are alarm/children/pending; the mask is applied
  // for the duration and restored after, and the handler runs
  // before returning, as POSIX requires.  Always returns EINTR.
  if (mask == nullptr)
    return EINVAL;
  sigset_t saved = signal_mask;
  for (int i = 0; i < 4; ++i)
    signal_mask.__signals[i] = mask->words[i];
  SigSet want{};
  for (int sig = 1; sig < NSIG; ++sig)
    if (!sigset_has(*mask, sig) && sig != SIGKILL_V)
      want.words[(sig - 1) / 32] |= 1ul << ((sig - 1) % 32);
  int sig = 0;
  int rc = sigtimedwait_impl(&want, &sig, 0, 0, false);
  signal_mask = saved;
  if (rc == 0)
    signal_raise(sig);
  return EINTR;
}

namespace {
struct AltStackState {
  void *sp;
  int flags;
  size_t size;
};
thread_local AltStackState alt_stack{nullptr, 2 /* SS_DISABLE */, 0};
thread_local bool on_alt_stack = false;
} // namespace
int sigaltstack_impl(const void *ss, void *old_ss) {
  if (old_ss != nullptr) {
    AltStackState out = alt_stack;
    if (on_alt_stack)
      out.flags |= 1; // SS_ONSTACK
    inline_memcpy(old_ss, &out, sizeof(out));
  }
  if (ss != nullptr) {
    if (on_alt_stack)
      return EPERM;
    AltStackState next;
    inline_memcpy(&next, ss, sizeof(next));
    if ((next.flags & ~2) != 0)
      return EINVAL;
    if ((next.flags & 2) == 0) {
      if (next.sp == nullptr || next.size < 8192 /* MINSIGSTKSZ */)
        return ENOMEM;
      if (!buffer_accessible(next.sp, next.size, true))
        return EFAULT;
    }
    alt_stack = next;
  }
  return 0;
}
int sigqueue_impl(int32_t pid, int sig, int value) {
  return partial::sigqueue(pid, sig, value);
}
int sigwaitinfo_impl(const SigSet *set, SigInfo *info, int64_t sec,
                     int32_t nsec, bool has_timeout) {
  int sig = 0;
  int rc = sigtimedwait_impl(set, &sig, sec, nsec, has_timeout);
  if (rc != 0)
    return rc;
  if (info != nullptr) {
    *info = SigInfo{};
    info->signo = sig;
    partial::QueuedSignal queued{};
    if (partial::sigqueue_take(sig, &queued)) {
      info->code = queued.code;
      info->pid = queued.pid;
      info->uid = queued.uid;
      info->value = queued.value;
      info->status = queued.value;
    } else {
      info->code = 0; // SI_USER
      info->pid = proc_self_pid();
      info->uid = static_cast<uint32_t>(partial::geteuid());
    }
  } else {
    partial::QueuedSignal queued{};
    partial::sigqueue_take(sig, &queued);
  }
  return 0;
}

// --- readiness ------------------------------------------------------------
// Masks: 1=read 2=write 4=error/hangup.  POLL values are mapped
// at the epoll boundary.

namespace {

int ext_ready(ExtObject *obj, int want);
int fd_ready_mask(int fd, int want);

void inotify_poll(ExtObject *obj);
void timerfd_update(ExtObject *obj) {
  if (obj->deadline_ns != 0 && clock_ns(obj->clock_id) >= obj->deadline_ns) {
    int64_t now = clock_ns(obj->clock_id);
    if (obj->interval_ns > 0) {
      uint64_t missed = static_cast<uint64_t>(
          (now - obj->deadline_ns) / obj->interval_ns + 1);
      obj->expirations += missed;
      obj->deadline_ns += static_cast<int64_t>(missed) * obj->interval_ns;
    } else {
      obj->expirations += 1;
      obj->deadline_ns = 0;
    }
  }
}

int fd_ready_mask(int fd, int want) {
  FdKind kind = fd_kind(fd);
  switch (kind) {
  case FdKind::FREE:
  case FdKind::RESERVED: // claimed by a concurrent open, not yet an fd
    return 4;
  case FdKind::FILE:
  case FdKind::DIR:
  case FdKind::NULL_DEV:
    return want & 3;
  case FdKind::NULL_IN:
    return want & 1;
  case FdKind::DEBUG_OUT:
    return want & 2;
  case FdKind::VIRTUAL_CONSOLE:
    return __wince_console_ready_fd != nullptr
               ? __wince_console_ready_fd(fd, want)
               : (want & 2);
  case FdKind::PIPE_FILE: {
    int ready = 0;
    if ((want & 1) && fd_pipe_ready(fd, false))
      ready |= 1;
    if ((want & 2) && fd_pipe_ready(fd, true))
      ready |= 2;
    return ready;
  }
  case FdKind::SOCKET: {
    if (__wince_socket_poll_fd == nullptr)
      return want & 3;
    int events = 0;
    if (want & 1)
      events |= 0x1; // POLLIN
    if (want & 2)
      events |= 0x4; // POLLOUT
    int revents = __wince_socket_poll_fd(fd, events);
    int ready = 0;
    if (revents & 0x1)
      ready |= 1;
    if (revents & 0x4)
      ready |= 2;
    if (revents & 0x18) // POLLERR|POLLHUP
      ready |= 4;
    return ready;
  }
  case FdKind::EXT: {
    auto id_or = fd_ext_id(fd);
    uintptr_t raw_id = id_or.has_value() ? id_or.value() : 0;
    if ((raw_id >> 24) != 0) // posix2 tag (ext_shim.h)
      return __wince_posix2_ext_ready != nullptr
                 ? __wince_posix2_ext_ready(raw_id, want)
                 : 4;
    int id = static_cast<int>(raw_id);
    lock_ext();
    ExtObject *obj = ext_lookup(id);
    int ready = obj != nullptr ? ext_ready(obj, want) : 4;
    unlock_ext();
    return ready;
  }
  }
  return 0;
}

// Caller holds ext lock.
int ext_ready(ExtObject *obj, int want) {
  switch (obj->kind) {
  case ExtKind::EVENTFD:
    return ((obj->counter > 0 && (want & 1)) ? 1 : 0) |
           ((obj->counter < ~0ULL - 1 && (want & 2)) ? 2 : 0);
  case ExtKind::TIMERFD:
    timerfd_update(obj);
    return obj->expirations > 0 && (want & 1) ? 1 : 0;
  case ExtKind::SIGNALFD: {
    if (!(want & 1))
      return 0;
    int alarm_seen = obj->last_alarm_count;
    int child_seen = obj->last_child_count;
    // Peek without consuming pending-set signals: check sources
    // directly instead of poll_consumable_signal.
    if (sigset_has(obj->sigmask, SIGALRM_V) && alarm_count != alarm_seen)
      return 1;
    if (sigset_has(obj->sigmask, SIGCHLD_V) &&
        proc_exited_child_count() > 0 &&
        proc_exited_child_count() != child_seen)
      return 1;
    for (int sig = 1; sig < NSIG; ++sig)
      if (sigset_has(obj->sigmask, sig) &&
          sigset_contains(signal_pending, sig))
        return 1;
    return 0;
  }
  case ExtKind::INOTIFY:
    inotify_poll(obj);
    return obj->queue_count > 0 && (want & 1) ? 1 : 0;
  case ExtKind::EPOLL: {
    if (!(want & 1))
      return 0;
    for (EpollReg *reg = obj->regs; reg != nullptr; reg = reg->next) {
      int reg_want = ((reg->events & 0x1) ? 1 : 0) |
                     ((reg->events & 0x4) ? 2 : 0);
      // Unlock around the nested check to avoid lock recursion
      // through fd_ready_mask -> ext_ready.
      unlock_ext();
      int ready = fd_ready_mask(reg->fd, reg_want | 4);
      lock_ext();
      if (ready != 0)
        return 1;
    }
    return 0;
  }
  case ExtKind::PTY_MASTER:
  case ExtKind::PTY_SLAVE: {
    int pair = obj->pair_fd;
    unlock_ext();
    int ready = fd_ready_mask(pair, want);
    lock_ext();
    return ready;
  }
  }
  return 0;
}

} // namespace

// --- epoll ------------------------------------------------------------------

namespace {
[[maybe_unused]] constexpr uint32_t EPOLLIN_V = 0x1;
[[maybe_unused]] constexpr uint32_t EPOLLOUT_V = 0x4;
[[maybe_unused]] constexpr uint32_t EPOLLERR_V = 0x8;
[[maybe_unused]] constexpr uint32_t EPOLLHUP_V = 0x10;
[[maybe_unused]] constexpr uint32_t EPOLLONESHOT_V = 0x40000000u;
[[maybe_unused]] constexpr uint32_t EPOLLET_V = 0x80000000u;
} // namespace

int epoll_create_impl(int flags) {
  if (flags & ~O_CLOEXEC_V)
    return -EINVAL;
  ExtObject *obj = ext_new(ExtKind::EPOLL, false);
  if (obj == nullptr)
    return -ENOMEM;
  return ext_alloc_fd(obj, flags);
}

int epoll_ctl_impl(int epfd, int op, int fd, uint32_t events, uint64_t data) {
  ExtObject *obj = ext_of_fd(epfd, ExtKind::EPOLL);
  if (obj == nullptr)
    return fd_is_open(epfd) ? EINVAL : EBADF;
  if (!fd_is_open(fd))
    return EBADF;
  if (epfd == fd)
    return EINVAL;
  lock_ext();
  EpollReg **link = &obj->regs;
  while (*link != nullptr && (*link)->fd != fd)
    link = &(*link)->next;
  int rc = 0;
  if (op == 1) { // EPOLL_CTL_ADD
    if (*link != nullptr) {
      rc = EEXIST;
    } else {
      auto *reg = static_cast<EpollReg *>(heap_alloc(sizeof(EpollReg)));
      if (reg == nullptr) {
        rc = ENOMEM;
      } else {
        *reg = EpollReg{};
        reg->fd = fd;
        reg->events = events;
        reg->data = data;
        reg->next = obj->regs;
        obj->regs = reg;
      }
    }
  } else if (op == 3) { // EPOLL_CTL_MOD
    if (*link == nullptr) {
      rc = ENOENT;
    } else {
      (*link)->events = events;
      (*link)->data = data;
      (*link)->oneshot_done = false;
      (*link)->et_ready = false;
    }
  } else if (op == 2) { // EPOLL_CTL_DEL
    if (*link == nullptr) {
      rc = ENOENT;
    } else {
      EpollReg *dead = *link;
      *link = dead->next;
      heap_free(dead);
    }
  } else {
    rc = EINVAL;
  }
  unlock_ext();
  return rc;
}

int epoll_wait_impl(int epfd, EpollEvent *events, int maxevents,
                    int timeout_ms, int *count) {
  ExtObject *obj = ext_of_fd(epfd, ExtKind::EPOLL);
  if (obj == nullptr)
    return fd_is_open(epfd) ? EINVAL : EBADF;
  if (events == nullptr || maxevents <= 0)
    return EINVAL;
  int64_t deadline =
      timeout_ms >= 0 ? monotonic_ns() + static_cast<int64_t>(timeout_ms) *
                                              1000000LL
                      : 0;
  for (;;) {
    int found = 0;
    lock_ext();
    for (EpollReg *reg = obj->regs; reg != nullptr && found < maxevents;
         reg = reg->next) {
      if (reg->oneshot_done)
        continue;
      int want = ((reg->events & EPOLLIN_V) ? 1 : 0) |
                 ((reg->events & EPOLLOUT_V) ? 2 : 0);
      int reg_fd = reg->fd;
      uint32_t reg_events = reg->events;
      unlock_ext();
      int ready = fd_ready_mask(reg_fd, want | 4);
      lock_ext();
      bool is_ready = ready != 0;
      if ((reg_events & EPOLLET_V) != 0) {
        bool was = reg->et_ready;
        reg->et_ready = is_ready;
        if (was)
          is_ready = false; // no new edge
      }
      if (!is_ready)
        continue;
      uint32_t out_events = 0;
      if (ready & 1)
        out_events |= EPOLLIN_V;
      if (ready & 2)
        out_events |= EPOLLOUT_V;
      if (ready & 4)
        out_events |= EPOLLERR_V | EPOLLHUP_V;
      events[found].events = out_events;
      events[found].data = reg->data;
      ++found;
      if ((reg_events & EPOLLONESHOT_V) != 0)
        reg->oneshot_done = true;
    }
    unlock_ext();
    if (found > 0) {
      *count = found;
      return 0;
    }
    if (timeout_ms == 0 || (timeout_ms > 0 && monotonic_ns() >= deadline)) {
      *count = 0;
      return 0;
    }
    pthread_impl::pthread_deliver_pending();
    ::Sleep(2);
  }
}

// --- eventfd ------------------------------------------------------------------

int eventfd_impl(unsigned initval, int flags) {
  // EFD_SEMAPHORE=1, EFD_CLOEXEC=0x80000, EFD_NONBLOCK=0x800.
  if (flags & ~(1 | O_CLOEXEC_V | O_NONBLOCK_V))
    return -EINVAL;
  ExtObject *obj = ext_new(ExtKind::EVENTFD, (flags & O_NONBLOCK_V) != 0);
  if (obj == nullptr)
    return -ENOMEM;
  obj->counter = initval;
  obj->semaphore_mode = (flags & 1) != 0;
  return ext_alloc_fd(obj, flags & (O_CLOEXEC_V | O_NONBLOCK_V));
}

// --- timerfd ------------------------------------------------------------------

int timerfd_create_impl(int clock_id, int flags) {
  // TFD_CLOEXEC/TFD_NONBLOCK share the O_ values.
  if (flags & ~(O_CLOEXEC_V | O_NONBLOCK_V))
    return -EINVAL;
  if (clock_id < 0 || clock_id > 7)
    return -EINVAL;
  ExtObject *obj = ext_new(ExtKind::TIMERFD, (flags & O_NONBLOCK_V) != 0);
  if (obj == nullptr)
    return -ENOMEM;
  obj->clock_id = clock_id;
  return ext_alloc_fd(obj, flags & (O_CLOEXEC_V | O_NONBLOCK_V));
}

int timerfd_settime_impl(int fd, int flags, int64_t value_sec,
                         int32_t value_nsec, int64_t interval_sec,
                         int32_t interval_nsec, int64_t *old_value_sec,
                         int32_t *old_value_nsec, int64_t *old_interval_sec,
                         int32_t *old_interval_nsec) {
  ExtObject *obj = ext_of_fd(fd, ExtKind::TIMERFD);
  if (obj == nullptr)
    return fd_is_open(fd) ? EINVAL : EBADF;
  if (value_sec < 0 || value_nsec < 0 || value_nsec >= 1000000000 ||
      interval_sec < 0 || interval_nsec < 0 || interval_nsec >= 1000000000)
    return EINVAL;
  lock_ext();
  timerfd_update(obj);
  int64_t now = clock_ns(obj->clock_id);
  int64_t old_left = obj->deadline_ns != 0 ? obj->deadline_ns - now : 0;
  if (old_left < 0)
    old_left = 0;
  if (old_value_sec != nullptr)
    *old_value_sec = old_left / 1000000000LL;
  if (old_value_nsec != nullptr)
    *old_value_nsec = static_cast<int32_t>(old_left % 1000000000LL);
  if (old_interval_sec != nullptr)
    *old_interval_sec = obj->interval_ns / 1000000000LL;
  if (old_interval_nsec != nullptr)
    *old_interval_nsec = static_cast<int32_t>(obj->interval_ns % 1000000000LL);
  int64_t value_ns = value_sec * 1000000000LL + value_nsec;
  if (value_ns == 0) {
    obj->deadline_ns = 0;
  } else if (flags & 1) { // TFD_TIMER_ABSTIME
    obj->deadline_ns = value_ns;
  } else {
    obj->deadline_ns = now + value_ns;
  }
  obj->interval_ns = interval_sec * 1000000000LL + interval_nsec;
  obj->expirations = 0;
  unlock_ext();
  return 0;
}

int timerfd_gettime_impl(int fd, int64_t *value_sec, int32_t *value_nsec,
                         int64_t *interval_sec, int32_t *interval_nsec) {
  ExtObject *obj = ext_of_fd(fd, ExtKind::TIMERFD);
  if (obj == nullptr)
    return fd_is_open(fd) ? EINVAL : EBADF;
  lock_ext();
  timerfd_update(obj);
  int64_t left =
      obj->deadline_ns != 0 ? obj->deadline_ns - clock_ns(obj->clock_id) : 0;
  if (left < 0)
    left = 0;
  if (value_sec != nullptr)
    *value_sec = left / 1000000000LL;
  if (value_nsec != nullptr)
    *value_nsec = static_cast<int32_t>(left % 1000000000LL);
  if (interval_sec != nullptr)
    *interval_sec = obj->interval_ns / 1000000000LL;
  if (interval_nsec != nullptr)
    *interval_nsec = static_cast<int32_t>(obj->interval_ns % 1000000000LL);
  unlock_ext();
  return 0;
}

// --- signalfd -----------------------------------------------------------------

int signalfd_impl(int fd, const SigSet *mask, int flags) {
  // SFD_CLOEXEC/SFD_NONBLOCK share the O_ values.
  if (flags & ~(O_CLOEXEC_V | O_NONBLOCK_V))
    return -EINVAL;
  if (mask == nullptr)
    return -EINVAL;
  if (fd >= 0) {
    ExtObject *obj = ext_of_fd(fd, ExtKind::SIGNALFD);
    if (obj == nullptr)
      return fd_is_open(fd) ? -EINVAL : -EBADF;
    lock_ext();
    obj->sigmask = *mask;
    unlock_ext();
    return fd;
  }
  ExtObject *obj = ext_new(ExtKind::SIGNALFD, (flags & O_NONBLOCK_V) != 0);
  if (obj == nullptr)
    return -ENOMEM;
  obj->sigmask = *mask;
  obj->last_alarm_count = alarm_count;
  obj->last_child_count = proc_exited_child_count();
  InterlockedExchange(&alarm_consumers, alarm_consumers + 1);
  int newfd = ext_alloc_fd(obj, flags & (O_CLOEXEC_V | O_NONBLOCK_V));
  if (newfd < 0)
    InterlockedExchange(&alarm_consumers, alarm_consumers - 1);
  return newfd;
}

// --- inotify --------------------------------------------------------------------
// Snapshot-diff polling: watches remember size/mtime/mode and, for
// directories, the entry list.  Readiness checks diff at most
// every 50 ms and queue IN_* events.  Latency is therefore up to
// ~50 ms and rapid create/delete pairs inside one interval are
// missed; that is the stated limit (no FS notification source).

namespace {
[[maybe_unused]] constexpr uint32_t IN_MODIFY_V = 0x2;
[[maybe_unused]] constexpr uint32_t IN_ATTRIB_V = 0x4;
[[maybe_unused]] constexpr uint32_t IN_CREATE_V = 0x100;
[[maybe_unused]] constexpr uint32_t IN_DELETE_V = 0x200;
[[maybe_unused]] constexpr uint32_t IN_DELETE_SELF_V = 0x400;
[[maybe_unused]] constexpr uint32_t IN_ISDIR_V = 0x40000000u;
[[maybe_unused]] constexpr uint32_t IN_ONESHOT_V = 0x80000000u;
[[maybe_unused]] constexpr uint32_t IN_ALL_EVENTS_V = 0xfff;

void inotify_queue(ExtObject *obj, int wd, uint32_t mask, const char *name) {
  if (obj->queue_count >= 64)
    return; // overflow events are dropped, not queued as IN_Q_OVERFLOW
  int slot = (obj->queue_head + obj->queue_count) % 64;
  obj->queue[slot].wd = wd;
  obj->queue[slot].mask = mask;
  obj->queue[slot].cookie = 0;
  str_copy(obj->queue[slot].name, name != nullptr ? name : "",
           sizeof(obj->queue[slot].name));
  ++obj->queue_count;
}

bool watch_snapshot(Watch *watch) {
  StatResult st;
  int rc = stat_at(AT_FDCWD_VALUE, watch->path, &st);
  watch->exists = rc == 0;
  if (!watch->exists)
    return false;
  watch->is_dir = (st.mode & 0170000) == 0040000;
  watch->size = st.size;
  watch->mtime_sec = st.mtime_sec;
  watch->mtime_nsec = st.mtime_nsec;
  watch->mode = st.mode;
  if (watch->is_dir) {
    auto dir = dir_open(watch->path);
    if (dir.has_value()) {
      int count = 0;
      while (dir_read(dir.value()) != nullptr)
        ++count;
      dir_rewind(dir.value());
      auto *entries = static_cast<WatchEntry *>(
          heap_alloc(sizeof(WatchEntry) * (count > 0 ? count : 1)));
      int filled = 0;
      if (entries != nullptr) {
        const DirEntry *entry;
        while ((entry = dir_read(dir.value())) != nullptr &&
               filled < count) {
          WatchEntry &out = entries[filled++];
          out = WatchEntry{};
          str_copy(out.name, entry->name, sizeof(out.name));
          out.is_dir = entry->type == 4;
          // Entry size/mtime for IN_MODIFY on children.
          char child[1024];
          size_t pos = 0;
          for (const char *p = watch->path; *p != '\0' && pos + 1 < sizeof(child); ++p)
            child[pos++] = *p;
          if (pos == 0 || child[pos - 1] != '/')
            child[pos++] = '/';
          for (const char *p = entry->name; *p != '\0' && pos + 1 < sizeof(child); ++p)
            child[pos++] = *p;
          child[pos] = '\0';
          StatResult child_st;
          if (stat_at(AT_FDCWD_VALUE, child, &child_st) == 0) {
            out.size = child_st.size;
            out.mtime_sec = child_st.mtime_sec;
            out.mtime_nsec = child_st.mtime_nsec;
          }
        }
      }
      dir_close(dir.value());
      heap_free(watch->entries);
      watch->entries = entries;
      watch->entry_count = filled;
    }
  }
  return true;
}

WatchEntry *find_entry(Watch *watch, const char *name) {
  for (int i = 0; i < watch->entry_count; ++i)
    if (str_eq(watch->entries[i].name, name))
      return &watch->entries[i];
  return nullptr;
}

// Caller holds ext lock.  Stats/listing happen under the lock:
// acceptable at this scale, and it keeps the snapshot consistent.
void inotify_poll_locked(ExtObject *obj) {
  int64_t now = monotonic_ns();
  if (now - obj->last_poll_ns < 50000000LL)
    return;
  obj->last_poll_ns = now;
  for (Watch *watch = obj->watches; watch != nullptr; watch = watch->next) {
    Watch before = *watch;
    WatchEntry *old_entries = watch->entries;
    int old_count = watch->entry_count;
    watch->entries = nullptr;
    watch->entry_count = 0;
    bool exists = watch_snapshot(watch);
    if (before.exists && !exists) {
      if (watch->mask & IN_DELETE_SELF_V)
        inotify_queue(obj, watch->wd, IN_DELETE_SELF_V, "");
    } else if (exists && before.exists) {
      if (!watch->is_dir) {
        if ((watch->size != before.size ||
             watch->mtime_sec != before.mtime_sec ||
             watch->mtime_nsec != before.mtime_nsec) &&
            (watch->mask & IN_MODIFY_V))
          inotify_queue(obj, watch->wd, IN_MODIFY_V, "");
        if (watch->mode != before.mode && (watch->mask & IN_ATTRIB_V))
          inotify_queue(obj, watch->wd, IN_ATTRIB_V, "");
      } else {
        // Diff directory entries against the old snapshot.
        Watch old_view = before;
        old_view.entries = old_entries;
        old_view.entry_count = old_count;
        for (int i = 0; i < watch->entry_count; ++i) {
          WatchEntry &entry = watch->entries[i];
          WatchEntry *old = find_entry(&old_view, entry.name);
          uint32_t isdir = entry.is_dir ? IN_ISDIR_V : 0;
          if (old == nullptr) {
            if (watch->mask & IN_CREATE_V)
              inotify_queue(obj, watch->wd, IN_CREATE_V | isdir, entry.name);
          } else if ((entry.size != old->size ||
                      entry.mtime_sec != old->mtime_sec ||
                      entry.mtime_nsec != old->mtime_nsec) &&
                     (watch->mask & IN_MODIFY_V)) {
            inotify_queue(obj, watch->wd, IN_MODIFY_V | isdir, entry.name);
          }
        }
        for (int i = 0; i < old_count; ++i) {
          if (find_entry(watch, old_entries[i].name) == nullptr &&
              (watch->mask & IN_DELETE_V)) {
            uint32_t isdir = old_entries[i].is_dir ? IN_ISDIR_V : 0;
            inotify_queue(obj, watch->wd, IN_DELETE_V | isdir,
                          old_entries[i].name);
          }
        }
      }
    }
    heap_free(old_entries);
    if (watch->mask & IN_ONESHOT_V && obj->queue_count > 0) {
      // One-shot watches are removed after the first event batch;
      // the mask is cleared so no further events queue.
      watch->mask = 0;
    }
  }
}

void inotify_poll(ExtObject *obj) { inotify_poll_locked(obj); }

} // namespace

int inotify_init_impl(int flags) {
  // IN_CLOEXEC/IN_NONBLOCK share the O_ values.
  if (flags & ~(O_CLOEXEC_V | O_NONBLOCK_V))
    return -EINVAL;
  ExtObject *obj = ext_new(ExtKind::INOTIFY, (flags & O_NONBLOCK_V) != 0);
  if (obj == nullptr)
    return -ENOMEM;
  return ext_alloc_fd(obj, flags & (O_CLOEXEC_V | O_NONBLOCK_V));
}

int inotify_add_watch_impl(int fd, const char *path, uint32_t mask, int *wd) {
  ExtObject *obj = ext_of_fd(fd, ExtKind::INOTIFY);
  if (obj == nullptr)
    return fd_is_open(fd) ? EINVAL : EBADF;
  if (path == nullptr)
    return EFAULT;
  StatResult st;
  int rc = stat_at(AT_FDCWD_VALUE, path, &st);
  if (rc != 0)
    return rc;
  lock_ext();
  // Same path: update the mask, keep the wd (Linux behaviour).
  for (Watch *watch = obj->watches; watch != nullptr; watch = watch->next) {
    if (str_eq(watch->path, path)) {
      watch->mask = (mask & IN_ALL_EVENTS_V) | (mask & IN_ONESHOT_V);
      *wd = watch->wd;
      unlock_ext();
      return 0;
    }
  }
  auto *watch = static_cast<Watch *>(heap_alloc(sizeof(Watch)));
  if (watch == nullptr) {
    unlock_ext();
    return ENOMEM;
  }
  *watch = Watch{};
  watch->wd = obj->next_wd++;
  watch->path = str_dup(path);
  watch->mask = (mask & IN_ALL_EVENTS_V) | (mask & IN_ONESHOT_V);
  if (watch->path == nullptr) {
    heap_free(watch);
    unlock_ext();
    return ENOMEM;
  }
  watch_snapshot(watch);
  watch->next = obj->watches;
  obj->watches = watch;
  *wd = watch->wd;
  unlock_ext();
  return 0;
}

int inotify_rm_watch_impl(int fd, int wd) {
  ExtObject *obj = ext_of_fd(fd, ExtKind::INOTIFY);
  if (obj == nullptr)
    return fd_is_open(fd) ? EINVAL : EBADF;
  lock_ext();
  Watch **link = &obj->watches;
  while (*link != nullptr && (*link)->wd != wd)
    link = &(*link)->next;
  if (*link == nullptr) {
    unlock_ext();
    return EINVAL;
  }
  Watch *dead = *link;
  *link = dead->next;
  heap_free(dead->path);
  heap_free(dead->entries);
  heap_free(dead);
  unlock_ext();
  return 0;
}

// --- EXT fd read/write/close (weak hooks from fd.cpp) ---------------------

namespace {

IoResult ext_read_locked(ExtObject *obj, void *buf, size_t count) {
  switch (obj->kind) {
  case ExtKind::EVENTFD: {
    if (count < 8)
      return {0, EINVAL};
    if (obj->counter == 0)
      return {0, EAGAIN};
    uint64_t value = obj->semaphore_mode ? 1 : obj->counter;
    obj->counter -= value;
    inline_memcpy(buf, &value, 8);
    return {8, 0};
  }
  case ExtKind::TIMERFD: {
    if (count < 8)
      return {0, EINVAL};
    timerfd_update(obj);
    if (obj->expirations == 0)
      return {0, EAGAIN};
    uint64_t value = obj->expirations;
    obj->expirations = 0;
    inline_memcpy(buf, &value, 8);
    return {8, 0};
  }
  case ExtKind::SIGNALFD: {
    // struct signalfd_siginfo is 128 bytes; ssi_signo first.
    if (count < 128)
      return {0, EINVAL};
    int alarm_seen = obj->last_alarm_count;
    int child_seen = obj->last_child_count;
    int sig = poll_consumable_signal(obj->sigmask, &alarm_seen, &child_seen);
    if (sig == 0)
      return {0, EAGAIN};
    obj->last_alarm_count = alarm_seen;
    obj->last_child_count = child_seen;
    auto *out = static_cast<unsigned char *>(buf);
    for (int i = 0; i < 128; ++i)
      out[i] = 0;
    uint32_t signo = static_cast<uint32_t>(sig);
    inline_memcpy(out, &signo, 4);
    int32_t pid = proc_self_pid();
    inline_memcpy(out + 12, &pid, 4); // ssi_pid
    return {128, 0};
  }
  case ExtKind::INOTIFY: {
    // struct inotify_event: wd, mask, cookie, len, name[].
    if (count < 16)
      return {0, EINVAL};
    inotify_poll(obj);
    if (obj->queue_count == 0)
      return {0, EAGAIN};
    size_t used = 0;
    while (obj->queue_count > 0) {
      InEvent &event = obj->queue[obj->queue_head];
      size_t name_len = str_len(event.name);
      size_t record = 16 + (name_len > 0 ? name_len + 1 : 0);
      record = (record + 3) & ~static_cast<size_t>(3);
      if (used + record > count)
        break;
      auto *out = static_cast<unsigned char *>(buf) + used;
      int32_t wd = event.wd;
      uint32_t len_field =
          static_cast<uint32_t>(record - 16);
      inline_memcpy(out, &wd, 4);
      inline_memcpy(out + 4, &event.mask, 4);
      inline_memcpy(out + 8, &event.cookie, 4);
      inline_memcpy(out + 12, &len_field, 4);
      for (size_t i = 16; i < record; ++i)
        out[i] = 0;
      if (name_len > 0)
        inline_memcpy(out + 16, event.name, name_len + 1);
      used += record;
      obj->queue_head = (obj->queue_head + 1) % 64;
      --obj->queue_count;
    }
    if (used == 0)
      return {0, EINVAL}; // buffer smaller than one event
    return {used, 0};
  }
  case ExtKind::EPOLL:
    return {0, EINVAL};
  case ExtKind::PTY_MASTER:
  case ExtKind::PTY_SLAVE:
    return {0, EAGAIN}; // handled by the caller (pair fd)
  }
  return {0, EINVAL};
}

} // namespace
} // namespace ext
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

extern "C" {

int64_t __wince_ext_read(uintptr_t raw_id, void *buf, size_t count,
                         int nonblock, int *error) {
  if ((raw_id >> 24) != 0) { // posix2 tag (ext_shim.h)
    if (__wince_posix2_ext_read == nullptr) {
      *error = EBADF;
      return -1;
    }
    return __wince_posix2_ext_read(raw_id, buf, count, nonblock, error);
  }
  int id = static_cast<int>(raw_id);
  using namespace LIBC_NAMESPACE::wince;
  using namespace LIBC_NAMESPACE::wince::ext;
  lock_ext();
  ExtObject *obj = ext_lookup(id);
  if (obj == nullptr) {
    unlock_ext();
    *error = EBADF;
    return -1;
  }
  if (obj->kind == ExtKind::PTY_MASTER || obj->kind == ExtKind::PTY_SLAVE) {
    int pair = obj->pair_fd;
    unlock_ext();
    IoResult r = fd_read(pair, buf, count);
    if (r.error != 0) {
      *error = r.error;
      return -1;
    }
    return static_cast<int64_t>(r.value);
  }
  for (;;) {
    IoResult r = ext_read_locked(obj, buf, count);
    if (r.error != EAGAIN || nonblock) {
      unlock_ext();
      if (r.error != 0) {
        *error = r.error;
        return -1;
      }
      return static_cast<int64_t>(r.value);
    }
    unlock_ext();
    LIBC_NAMESPACE::wince::pthread_impl::pthread_deliver_pending();
    ::Sleep(2);
    lock_ext();
    obj = ext_lookup(id);
    if (obj == nullptr) {
      unlock_ext();
      *error = EBADF;
      return -1;
    }
  }
}

int64_t __wince_ext_write(uintptr_t raw_id, const void *buf, size_t count,
                          int nonblock, int *error) {
  if ((raw_id >> 24) != 0) {
    if (__wince_posix2_ext_write == nullptr) {
      *error = EBADF;
      return -1;
    }
    return __wince_posix2_ext_write(raw_id, buf, count, nonblock, error);
  }
  int id = static_cast<int>(raw_id);
  using namespace LIBC_NAMESPACE::wince;
  using namespace LIBC_NAMESPACE::wince::ext;
  lock_ext();
  ExtObject *obj = ext_lookup(id);
  if (obj == nullptr) {
    unlock_ext();
    *error = EBADF;
    return -1;
  }
  if (obj->kind == ExtKind::PTY_MASTER || obj->kind == ExtKind::PTY_SLAVE) {
    int pair = obj->pair_fd;
    unlock_ext();
    IoResult r = fd_write(pair, buf, count);
    if (r.error != 0) {
      *error = r.error;
      return -1;
    }
    return static_cast<int64_t>(r.value);
  }
  if (obj->kind != ExtKind::EVENTFD) {
    unlock_ext();
    *error = EINVAL;
    return -1;
  }
  if (count < 8) {
    unlock_ext();
    *error = EINVAL;
    return -1;
  }
  uint64_t value;
  LIBC_NAMESPACE::inline_memcpy(&value, buf, 8);
  if (value == ~0ULL) {
    unlock_ext();
    *error = EINVAL;
    return -1;
  }
  for (;;) {
    if (obj->counter + value < ~0ULL - 1) {
      obj->counter += value;
      unlock_ext();
      return 8;
    }
    if (nonblock) {
      unlock_ext();
      *error = EAGAIN;
      return -1;
    }
    unlock_ext();
    ::Sleep(2);
    lock_ext();
    obj = ext_lookup(id);
    if (obj == nullptr || obj->kind != ExtKind::EVENTFD) {
      unlock_ext();
      *error = EBADF;
      return -1;
    }
  }
}

int __wince_ext_close(uintptr_t raw_id) {
  if ((raw_id >> 24) != 0)
    return __wince_posix2_ext_close != nullptr
               ? __wince_posix2_ext_close(raw_id)
               : EBADF;
  int id = static_cast<int>(raw_id);
  using namespace LIBC_NAMESPACE::wince;
  using namespace LIBC_NAMESPACE::wince::ext;
  lock_ext();
  ExtObject *obj = ext_lookup(id);
  if (obj == nullptr) {
    unlock_ext();
    return EBADF;
  }
  ext_objects[id - 1] = nullptr;
  int pair_fd = -1;
  if (obj->kind == ExtKind::EPOLL) {
    EpollReg *reg = obj->regs;
    while (reg != nullptr) {
      EpollReg *next = reg->next;
      heap_free(reg);
      reg = next;
    }
  } else if (obj->kind == ExtKind::INOTIFY) {
    Watch *watch = obj->watches;
    while (watch != nullptr) {
      Watch *next = watch->next;
      heap_free(watch->path);
      heap_free(watch->entries);
      heap_free(watch);
      watch = next;
    }
  } else if (obj->kind == ExtKind::SIGNALFD) {
    InterlockedExchange(&alarm_consumers, alarm_consumers - 1);
  } else if (obj->kind == ExtKind::PTY_MASTER ||
             obj->kind == ExtKind::PTY_SLAVE) {
    pair_fd = obj->pair_fd;
    PtyShared *pty = obj->pty;
    if (pty != nullptr) {
      if (obj->kind == ExtKind::PTY_MASTER)
        pty->master_open = false;
      else
        pty->slave_open = false;
      if (--pty->refcount <= 0) {
        for (int i = 0; i < 64; ++i)
          if (pty_registry[i] == pty)
            pty_registry[i] = nullptr;
        heap_free(pty);
      }
    }
  }
  heap_free(obj);
  unlock_ext();
  if (pair_fd >= 0)
    fd_close(pair_fd);
  return 0;
}

int __wince_ext_ready_fd(int fd, int want_mask) {
  using namespace LIBC_NAMESPACE::wince;
  using namespace LIBC_NAMESPACE::wince::ext;
  return fd_ready_mask(fd, want_mask);
}

void __wince_ext_fd_closed(int fd) {
  using namespace LIBC_NAMESPACE::wince;
  using namespace LIBC_NAMESPACE::wince::ext;
  if (__wince_posix2_fd_closed != nullptr)
    __wince_posix2_fd_closed(fd);
  lock_ext();
  for (int i = 0; i < MAX_EXT_OBJECTS; ++i) {
    ExtObject *obj = ext_objects[i];
    if (obj == nullptr || obj->kind != ExtKind::EPOLL)
      continue;
    EpollReg **link = &obj->regs;
    while (*link != nullptr) {
      if ((*link)->fd == fd) {
        EpollReg *dead = *link;
        *link = dead->next;
        heap_free(dead);
      } else {
        link = &(*link)->next;
      }
    }
  }
  unlock_ext();
}

} // extern "C"

namespace LIBC_NAMESPACE_DECL {
namespace wince {
// Weak so ext does not pull the ws2 socket layer into programs
// that never use sockets (hello must not import ws2).
__attribute__((weak)) int sock_socketpair(int domain, int type,
                                          int protocol, int sv[2]);
namespace ext {

// --- semaphores -----------------------------------------------------------
// CreateSemaphoreW is a real kernel semaphore, so named semaphores
// work across processes.  sem_t storage: handle, magic, count
// estimate (ReleaseSemaphore reports the previous count, which
// keeps the estimate exact for post/wait through this layer).

namespace {
[[maybe_unused]] constexpr uintptr_t SEM_MAGIC = 0x53454d31; // "SEM1"
struct SemStorage {
  uintptr_t handle;
  uintptr_t magic;
  int32_t count;
  int32_t named;
};
SemStorage *sem_of(void *sem) {
  if (sem == nullptr)
    return nullptr;
  auto *storage = static_cast<SemStorage *>(sem);
  return storage->magic == SEM_MAGIC ? storage : nullptr;
}
} // namespace

int sem_init_impl(void *sem, int pshared, unsigned value) {
  if (sem == nullptr)
    return EINVAL;
  if (value > 32767)
    return EINVAL;
  // pshared unnamed semaphores would need the object in shared
  // memory; the handle itself is process-local here, so pshared
  // is accepted but only same-process use is meaningful (stated).
  (void)pshared;
  HANDLE handle = ::CreateSemaphoreW(nullptr, static_cast<int32_t>(value),
                                     32767, nullptr);
  if (handle == nullptr)
    return ENOSPC;
  auto *storage = static_cast<SemStorage *>(sem);
  storage->handle = reinterpret_cast<uintptr_t>(handle);
  storage->magic = SEM_MAGIC;
  storage->count = static_cast<int32_t>(value);
  storage->named = 0;
  return 0;
}

int sem_destroy_impl(void *sem) {
  SemStorage *storage = sem_of(sem);
  if (storage == nullptr)
    return EINVAL;
  ::CloseHandle(reinterpret_cast<HANDLE>(storage->handle));
  storage->magic = 0;
  storage->handle = 0;
  return 0;
}

int sem_post_impl(void *sem) {
  SemStorage *storage = sem_of(sem);
  if (storage == nullptr)
    return EINVAL;
  int32_t previous = 0;
  if (!::ReleaseSemaphore(reinterpret_cast<HANDLE>(storage->handle), 1,
                          &previous))
    return EINVAL;
  storage->count = previous + 1;
  return 0;
}

int sem_wait_impl(void *sem) {
  SemStorage *storage = sem_of(sem);
  if (storage == nullptr)
    return EINVAL;
  for (;;) {
    pthread_impl::pthread_testcancel();
    DWORD rc = ::WaitForSingleObject(
        reinterpret_cast<HANDLE>(storage->handle), 10);
    if (rc == 0) {
      if (storage->count > 0)
        --storage->count;
      return 0;
    }
    if (rc != 258) // WAIT_TIMEOUT
      return EINVAL;
  }
}

int sem_trywait_impl(void *sem) {
  SemStorage *storage = sem_of(sem);
  if (storage == nullptr)
    return EINVAL;
  DWORD rc =
      ::WaitForSingleObject(reinterpret_cast<HANDLE>(storage->handle), 0);
  if (rc == 0) {
    if (storage->count > 0)
      --storage->count;
    return 0;
  }
  return EAGAIN;
}

int sem_timedwait_impl(void *sem, int64_t sec, int32_t nsec) {
  SemStorage *storage = sem_of(sem);
  if (storage == nullptr)
    return EINVAL;
  if (sec < 0 || nsec < 0 || nsec >= 1000000000)
    return EINVAL;
  int64_t deadline = sec * 1000000000LL + nsec; // CLOCK_REALTIME
  for (;;) {
    pthread_impl::pthread_testcancel();
    int64_t left = deadline - realtime_ns();
    if (left <= 0) {
      DWORD rc = ::WaitForSingleObject(
          reinterpret_cast<HANDLE>(storage->handle), 0);
      if (rc == 0) {
        if (storage->count > 0)
          --storage->count;
        return 0;
      }
      return ETIMEDOUT;
    }
    DWORD slice = static_cast<DWORD>(left / 1000000LL);
    if (slice > 10)
      slice = 10;
    DWORD rc = ::WaitForSingleObject(
        reinterpret_cast<HANDLE>(storage->handle), slice);
    if (rc == 0) {
      if (storage->count > 0)
        --storage->count;
      return 0;
    }
    if (rc != 258)
      return EINVAL;
  }
}

int sem_getvalue_impl(void *sem, int *value) {
  SemStorage *storage = sem_of(sem);
  if (storage == nullptr || value == nullptr)
    return EINVAL;
  *value = storage->count;
  return 0;
}

void *sem_open_impl(const char *name, int oflag, unsigned mode,
                    unsigned value, int *error) {
  (void)mode;
  if (name == nullptr || name[0] != '/' || name[1] == '\0') {
    *error = EINVAL;
    return nullptr;
  }
  for (const char *p = name + 1; *p != '\0'; ++p)
    if (*p == '/') {
      *error = EINVAL;
      return nullptr;
    }
  if (value > 32767) {
    *error = EINVAL;
    return nullptr;
  }
  // Kernel object name from the POSIX name (hashed, fixed prefix).
  char object_name[40];
  uint32_t h = 2166136261u;
  for (const char *p = name; *p != '\0'; ++p)
    h = (h ^ static_cast<unsigned char>(*p)) * 16777619u;
  const char *prefix = "wince-sem-";
  size_t pos = 0;
  for (const char *p = prefix; *p != '\0'; ++p)
    object_name[pos++] = *p;
  for (int i = 7; i >= 0; --i) {
    int digit = static_cast<int>((h >> (4 * i)) & 0xf);
    object_name[pos++] =
        static_cast<char>(digit < 10 ? '0' + digit : 'a' + digit - 10);
  }
  object_name[pos] = '\0';
  WCHAR wide[48];
  __wince_utf8_to_utf16(wide, 48, object_name);
  bool create = (oflag & O_CREAT_V) != 0;
  bool excl = (oflag & O_EXCL_V) != 0;
  HANDLE handle = ::CreateSemaphoreW(
      nullptr, static_cast<int32_t>(create ? value : 0), 32767, wide);
  if (handle == nullptr) {
    *error = ENOSPC;
    return nullptr;
  }
  DWORD last = ::GetLastError();
  if (!create && last != 183 /* ERROR_ALREADY_EXISTS */) {
    // Created a fresh object when the caller wanted an existing
    // one: close it and report ENOENT.  (A race with another
    // creator can still slip through; stated limit.)
    ::CloseHandle(handle);
    *error = ENOENT;
    return nullptr;
  }
  if (create && excl && last == 183) {
    ::CloseHandle(handle);
    *error = EEXIST;
    return nullptr;
  }
  auto *storage = static_cast<SemStorage *>(heap_alloc(sizeof(SemStorage)));
  if (storage == nullptr) {
    ::CloseHandle(handle);
    *error = ENOMEM;
    return nullptr;
  }
  storage->handle = reinterpret_cast<uintptr_t>(handle);
  storage->magic = SEM_MAGIC;
  storage->count = static_cast<int32_t>(value);
  storage->named = 1;
  return storage;
}

int sem_close_impl(void *sem) {
  SemStorage *storage = sem_of(sem);
  if (storage == nullptr)
    return EINVAL;
  ::CloseHandle(reinterpret_cast<HANDLE>(storage->handle));
  storage->magic = 0;
  heap_free(storage);
  return 0;
}

int sem_unlink_impl(const char *name) {
  // The kernel object dies with its last handle; there is no
  // name to remove separately.  Validate and succeed.
  if (name == nullptr || name[0] != '/')
    return EINVAL;
  return 0;
}

// --- pty / termios ----------------------------------------------------------
// A pty pair is a socketpair with shared termios state.  There is
// no line discipline: bytes pass through raw, termios settings are
// stored and reported (tcgetattr/tcsetattr round-trip, isatty is
// true on both ends).  /dev/ptmx and /dev/pts/N open through the
// fd layer's special-path hook.

namespace {
TermiosState default_termios() {
  TermiosState t{};
  t.iflag = 0x2 | 0x100 | 0x400;   // BRKINT ICRNL IXON (Linux values)
  t.oflag = 0x1;                   // OPOST
  t.cflag = 0x30 | 0x80;           // CS8 CREAD
  t.lflag = 0x2 | 0x8 | 0x1 | 0x8000; // ICANON ECHO ISIG IEXTEN
  t.line = 0;
  const unsigned char cc[32] = {3, 28, 127, 21, 4, 0, 1, 0, 17, 19, 26,
                                0, 18, 15, 23, 22, 0, 0, 0, 0, 0, 0, 0, 0,
                                0, 0, 0, 0, 0, 0, 0, 0};
  inline_memcpy(t.cc, cc, 32);
  t.ispeed = 38400;
  t.ospeed = 38400;
  return t;
}

int pty_alloc_pair_fd(ExtKind kind, PtyShared *pty, int pair_fd, int flags) {
  ExtObject *obj = ext_new(kind, (flags & O_NONBLOCK_V) != 0);
  if (obj == nullptr)
    return -ENOMEM;
  obj->pty = pty;
  obj->pair_fd = pair_fd;
  lock_ext();
  ++pty->refcount;
  if (kind == ExtKind::PTY_MASTER)
    pty->master_open = true;
  else
    pty->slave_open = true;
  unlock_ext();
  int fd = ext_alloc_fd(obj, flags);
  if (fd < 0) {
    lock_ext();
    --pty->refcount;
    unlock_ext();
  }
  return fd;
}

} // namespace

int posix_openpt_impl(int flags) {
  if (flags & ~(O_RDWR_V | O_NOCTTY_V | O_CLOEXEC_V | O_NONBLOCK_V))
    return -EINVAL;
  int pair[2];
  if (sock_socketpair == nullptr ||
      sock_socketpair(AF_UNIX_V, SOCK_STREAM_V, 0, pair) != 0)
    return -EIO;
  auto *pty = static_cast<PtyShared *>(heap_alloc(sizeof(PtyShared)));
  if (pty == nullptr) {
    fd_close(pair[0]);
    fd_close(pair[1]);
    return -ENOMEM;
  }
  *pty = PtyShared{};
  pty->termios = default_termios();
  pty->fg_pgrp = proc_self_pgid();
  lock_ext();
  pty->number = pty_next_number++;
  for (int i = 0; i < 64; ++i)
    if (pty_registry[i] == nullptr) {
      pty_registry[i] = pty;
      break;
    }
  unlock_ext();
  // The slave end is kept open inside the master object until
  // the slave is opened via /dev/pts/N, so master reads do not
  // see EOF before the slave exists.  pair[1] is handed over by
  // the special-path hook.
  pty->pending_slave_fd = pair[1];
  int fd = pty_alloc_pair_fd(ExtKind::PTY_MASTER, pty, pair[0], flags);
  if (fd < 0) {
    fd_close(pair[0]);
    fd_close(pair[1]);
    return fd;
  }
  return fd;
}

int grantpt_impl(int fd) {
  return ext_of_fd(fd, ExtKind::PTY_MASTER) != nullptr ? 0
         : fd_is_open(fd)                             ? EINVAL
                                                      : EBADF;
}
int unlockpt_impl(int fd) { return grantpt_impl(fd); }

int ptsname_r_impl(int fd, char *buf, size_t len) {
  ExtObject *obj = ext_of_fd(fd, ExtKind::PTY_MASTER);
  if (obj == nullptr)
    return fd_is_open(fd) ? EINVAL : EBADF;
  if (buf == nullptr || len == 0)
    return EINVAL;
  char text[32];
  const char *prefix = "/dev/pts/";
  size_t pos = 0;
  for (const char *p = prefix; *p != '\0'; ++p)
    text[pos++] = *p;
  int number = obj->pty != nullptr ? obj->pty->number : 0;
  char digits[12];
  int nd = 0;
  do {
    digits[nd++] = static_cast<char>('0' + number % 10);
    number /= 10;
  } while (number != 0);
  while (nd > 0)
    text[pos++] = digits[--nd];
  text[pos] = '\0';
  if (pos + 1 > len)
    return ERANGE;
  str_copy(buf, text, len);
  return 0;
}

const char *ptsname_impl(int fd) {
  static thread_local char buf[32];
  return ptsname_r_impl(fd, buf, sizeof(buf)) == 0 ? buf : nullptr;
}

int openpty_impl(int *amaster, int *aslave, char *name, const void *termios,
                 const void *winsize) {
  (void)winsize; // window size is not modelled
  if (amaster == nullptr || aslave == nullptr)
    return EINVAL;
  int master = posix_openpt_impl(O_RDWR_V | O_NOCTTY_V);
  if (master < 0)
    return -master;
  char slave_name[32];
  int rc = ptsname_r_impl(master, slave_name, sizeof(slave_name));
  if (rc != 0) {
    fd_close(master);
    return rc;
  }
  auto slave = fd_open_flags(AT_FDCWD_VALUE, slave_name, O_RDWR_V);
  if (!slave.has_value()) {
    fd_close(master);
    return slave.error();
  }
  if (termios != nullptr) {
    TermiosState state;
    inline_memcpy(&state, termios, sizeof(state));
    tcsetattr_impl(slave.value(), 0, &state);
  }
  if (name != nullptr)
    str_copy(name, slave_name, 32);
  *amaster = master;
  *aslave = slave.value();
  return 0;
}

int login_tty_impl(int fd) {
  if (!fd_is_open(fd))
    return EBADF;
  // No controlling-terminal concept: dup onto 0/1/2 is the part
  // that matters to callers.
  for (int target = 0; target < 3; ++target) {
    auto duped = fd_dup(fd, 0, target);
    if (!duped.has_value())
      return duped.error();
  }
  if (fd > 2)
    fd_close(fd);
  return 0;
}

namespace {
PtyShared *pty_of_fd(int fd) {
  auto id_or = fd_ext_id(fd);
  if (!id_or.has_value())
    return nullptr;
  int id = static_cast<int>(id_or.value());
  lock_ext();
  ExtObject *obj = ext_lookup(id);
  PtyShared *pty = obj != nullptr ? obj->pty : nullptr;
  unlock_ext();
  return pty;
}
} // namespace

int tcgetattr_impl(int fd, TermiosState *out) {
  if (out == nullptr)
    return EINVAL;
  PtyShared *pty = pty_of_fd(fd);
  if (pty == nullptr)
    return fd_is_open(fd) ? ENOTTY : EBADF;
  lock_ext();
  *out = pty->termios;
  unlock_ext();
  return 0;
}

int tcsetattr_impl(int fd, int action, const TermiosState *in) {
  if (in == nullptr || action < 0 || action > 2)
    return EINVAL;
  PtyShared *pty = pty_of_fd(fd);
  if (pty == nullptr)
    return fd_is_open(fd) ? ENOTTY : EBADF;
  lock_ext();
  pty->termios = *in;
  unlock_ext();
  return 0;
}

int tcdrain_impl(int fd) {
  return pty_of_fd(fd) != nullptr ? 0 : fd_is_open(fd) ? ENOTTY : EBADF;
}
int tcflush_impl(int fd, int queue) {
  if (queue < 0 || queue > 2)
    return EINVAL;
  return tcdrain_impl(fd);
}
int tcflow_impl(int fd, int action) {
  if (action < 0 || action > 3)
    return EINVAL;
  return tcdrain_impl(fd);
}
int tcgetpgrp_impl(int fd, int32_t *pgrp) {
  PtyShared *pty = pty_of_fd(fd);
  if (pty == nullptr)
    return fd_is_open(fd) ? ENOTTY : EBADF;
  *pgrp = pty->fg_pgrp;
  return 0;
}
int tcsetpgrp_impl(int fd, int32_t pgrp) {
  PtyShared *pty = pty_of_fd(fd);
  if (pty == nullptr)
    return fd_is_open(fd) ? ENOTTY : EBADF;
  pty->fg_pgrp = pgrp;
  return 0;
}

int ttyname_r_impl(int fd, char *buf, size_t len) {
  if (buf == nullptr || len == 0)
    return EINVAL;
  PtyShared *pty = pty_of_fd(fd);
  if (pty != nullptr) {
    char text[32];
    const char *prefix = "/dev/pts/";
    size_t pos = 0;
    for (const char *p = prefix; *p != '\0'; ++p)
      text[pos++] = *p;
    int number = pty->number;
    char digits[12];
    int nd = 0;
    do {
      digits[nd++] = static_cast<char>('0' + number % 10);
      number /= 10;
    } while (number != 0);
    while (nd > 0)
      text[pos++] = digits[--nd];
    text[pos] = '\0';
    if (pos + 1 > len)
      return ERANGE;
    str_copy(buf, text, len);
    return 0;
  }
  // /dev/tty here is a debug-output sink with no terminal
  // behind it (fd.cpp): naming it as a tty would claim line
  // discipline and termios semantics that do not exist, and
  // tcgetattr on it already fails ENOTTY.  Only pty ends are
  // ttys in this layer.
  return fd_is_open(fd) ? ENOTTY : EBADF;
}

const char *ttyname_impl(int fd) {
  static thread_local char buf[64];
  return ttyname_r_impl(fd, buf, sizeof(buf)) == 0 ? buf : nullptr;
}

// 1 = tty (a pty end), 0 = open but not a tty, -EBADF = not
// open.  The entrypoint turns the last two into errno
// ENOTTY/EBADF, as POSIX isatty requires; stdio fds, files,
// sockets, pipes and the /dev/tty debug sink are not ttys.
int isatty_impl(int fd) {
  if (!fd_is_open(fd))
    return -EBADF;
  // Same predicate as __wince_fd_is_terminal (complete.cpp):
  // virtual-console fds and pty ends are terminals.  Attach/
  // detach/set_std_handle change the std slots' kinds, so both
  // answers move together.
  if (fd_kind(fd) == FdKind::VIRTUAL_CONSOLE)
    return 1;
  return pty_of_fd(fd) != nullptr ? 1 : 0;
}

// --- /dev/ptmx and /dev/pts/N (weak hook from fd.cpp) ----------------------

} // namespace ext
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

extern "C" int __wince_ext_open_special(const char *resolved, int flags,
                                        int *error) {
  using namespace LIBC_NAMESPACE::wince;
  using namespace LIBC_NAMESPACE::wince::ext;
  auto ends_with = [](const char *s, const char *suffix) {
    size_t n = 0, m = 0;
    while (s[n] != '\0')
      ++n;
    while (suffix[m] != '\0')
      ++m;
    if (m > n)
      return false;
    for (size_t i = 0; i < m; ++i)
      if (s[n - m + i] != suffix[i])
        return false;
    return true;
  };
  // /proc/self/ns/<type>: namespace descriptor for setns.
  if (__wince_posix2_namespace_open != nullptr) {
    int ns_error = 0;
    int ns_fd = __wince_posix2_namespace_open(resolved, flags, &ns_error);
    if (ns_fd >= 0)
      return ns_fd;
    if (ns_fd == -1) {
      *error = ns_error != 0 ? ns_error : EIO;
      return -1;
    }
    // -2: not a namespace path, fall through.
  }
  if (ends_with(resolved, "/dev/ptmx")) {
    int fd = posix_openpt_impl(O_RDWR_V | O_NOCTTY_V |
                               (flags & (O_CLOEXEC_V | O_NONBLOCK_V)));
    if (fd < 0) {
      *error = -fd;
      return -1;
    }
    return fd;
  }
  // /dev/pts/N
  const char *pts = nullptr;
  for (const char *p = resolved; *p != '\0'; ++p) {
    const char *needle = "/dev/pts/";
    size_t i = 0;
    while (needle[i] != '\0' && p[i] == needle[i])
      ++i;
    if (needle[i] == '\0')
      pts = p + i;
  }
  if (pts == nullptr || *pts == '\0')
    return -2; // not ours
  int number = 0;
  for (const char *p = pts; *p != '\0'; ++p) {
    if (*p < '0' || *p > '9')
      return -2;
    number = number * 10 + (*p - '0');
  }
  lock_ext();
  PtyShared *pty = nullptr;
  for (int i = 0; i < 64; ++i)
    if (pty_registry[i] != nullptr && pty_registry[i]->number == number)
      pty = pty_registry[i];
  if (pty == nullptr || pty->pending_slave_fd < 0) {
    unlock_ext();
    *error = ENOENT;
    return -1;
  }
  int slave_pair = pty->pending_slave_fd;
  pty->pending_slave_fd = -1;
  unlock_ext();
  int fd = pty_alloc_pair_fd(ExtKind::PTY_SLAVE, pty, slave_pair, flags);
  if (fd < 0) {
    *error = -fd;
    return -1;
  }
  return fd;
}

namespace LIBC_NAMESPACE_DECL {
namespace wince {
// Weak so ext does not pull the ws2 socket layer into programs
// that never use sockets (hello must not import ws2).
__attribute__((weak)) int sock_socketpair(int domain, int type,
                                          int protocol, int sv[2]);
namespace ext {

// --- system / popen / exec --------------------------------------------------
// There is no shell on the device, so system()/popen() run a
// small shell implemented here over posix_spawn: pipelines,
// redirection (>, >>, <, 2>, 2>&1, &>), sequencing (; && ||),
// quoting, $VAR/${VAR}/$?/$$ expansion, ~ expansion, comments,
// assignment prefixes, and the builtins cd/export/unset/exit/
// true/false/:/echo/pwd.  Exit statuses follow shell convention
// (127 command not found, 126 cannot execute, 2 syntax error,
// 1 redirection failure), encoded as a wait status.
//
// Also: pathname expansion (glob * ? [class], dotfiles only
// on a leading dot, sorted, no match stays literal), command
// substitution ($(...) and backquotes, trailing newlines
// stripped, captured through a temp file), subshells (...)
// with isolated cwd/vars, background pipelines (&, $!, wait/
// jobs builtins; system() joins background jobs before
// returning so no thread outlives the Shell), and
// here-documents (<<EOF, <<-EOF tab stripping, quoted
// delimiter disables expansion).  Stated limits (Partial, not
// silent): no job control (fg/bg, SIGTSTP), no functions/
// aliases, no arithmetic expansion, subshell stderr
// redirection is not applied (stdout/stdin are), glob does
// not follow symlinked dirs specially.  A pipeline stage that
// is a builtin runs in this process (output written to the
// pipe), so cd/export in a pipeline do not affect the parent
// shell state, matching subshell semantics.

namespace {

struct ShellRedir {
  int fd = 1;
  // 0=read 1=write-trunc 2=write-append 3=dup 4=here-doc
  int kind = 0;
  char *path = nullptr; // raw word; here-doc body for kind 4
  int dup_from = -1;    // kind 4: 1 = expand body, 0 = literal
};

struct ShellStage {
  char **argv = nullptr; // raw words
  int argc = 0;
  int cap = 0;
  char **assign = nullptr; // raw NAME=value words
  int nassign = 0;
  ShellRedir redirs[8];
  int nredir = 0;
  char *subshell = nullptr; // inner command text for ( ... )
};

struct ShellPipeline {
  ShellStage stages[8];
  int nstage = 0;
  int connector = 0; // after this pipeline: 0=end 1=';' 2='&&' 3='||'
  bool background = false;
};

struct ShellJob {
  HANDLE thread = nullptr;
  unsigned id = 0; // $! value (thread id)
  int status = 0;
  bool done = false;
  bool joined = false;
  void *job_shell = nullptr; // Shell*, owned
  ShellPipeline *pipe = nullptr;
  int in_fd = -1;
  int out_fd = -1;
};

struct Shell {
  ShellPipeline pipes[16];
  int npipes = 0;
  char **vars = nullptr; // shell-local NAME=value
  int nvars = 0;
  int varcap = 0;
  int last_status = 0; // plain exit code, for $?
  int last_bg = 0;     // $!
  bool parse_error = false;
  ShellJob jobs[16];
  int njobs = 0;
};

char *shell_capture(Shell *sh, const char *command);
int shell_execute2(const char *command, int in_fd, int out_fd,
                   Shell *parent, char **assigns, int nassign);

bool shell_is_name_start(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}
bool shell_is_name_char(char c) {
  return shell_is_name_start(c) || (c >= '0' && c <= '9');
}

// Growable byte buffer for expansion.
struct ShellBuf {
  char *data = nullptr;
  size_t len = 0;
  size_t cap = 0;
  bool oom = false;
  void put(const char *s, size_t n) {
    if (oom)
      return;
    if (len + n + 1 > cap) {
      size_t next = cap == 0 ? 128 : cap * 2;
      while (next < len + n + 1)
        next *= 2;
      auto *grown = static_cast<char *>(heap_realloc(data, next));
      if (grown == nullptr) {
        oom = true;
        return;
      }
      data = grown;
      cap = next;
    }
    inline_memcpy(data + len, s, n);
    len += n;
    data[len] = '\0';
  }
  void putc(char c) { put(&c, 1); }
  void puts(const char *s) { put(s, str_len(s)); }
  void put_int(int v) {
    char digits[16];
    size_t nd = 0;
    bool neg = v < 0;
    uint32_t u = neg ? static_cast<uint32_t>(-(v + 1)) + 1
                     : static_cast<uint32_t>(v);
    do {
      digits[nd++] = static_cast<char>('0' + u % 10);
      u /= 10;
    } while (u != 0);
    if (neg)
      putc('-');
    while (nd > 0)
      putc(digits[--nd]);
  }
  char *finish() {
    if (oom) {
      heap_free(data);
      return nullptr;
    }
    if (data == nullptr)
      return str_dup("");
    return data;
  }
};

const char *shell_var(Shell *sh, const char *name, size_t name_len) {
  for (int i = sh->nvars - 1; i >= 0; --i) {
    const char *v = sh->vars[i];
    size_t j = 0;
    while (j < name_len && v[j] == name[j])
      ++j;
    if (j == name_len && v[j] == '=')
      return v + j + 1;
  }
  // Fall back to the process environment.
  auto &manager = internal::EnvironmentManager::get_instance();
  for (char **it = manager.begin(); it != manager.end(); ++it) {
    const char *v = *it;
    size_t j = 0;
    while (j < name_len && v[j] == name[j])
      ++j;
    if (j == name_len && v[j] == '=')
      return v + j + 1;
  }
  return nullptr;
}

void shell_set_var(Shell *sh, const char *name_value) {
  size_t name_len = 0;
  while (name_value[name_len] != '\0' && name_value[name_len] != '=')
    ++name_len;
  for (int i = 0; i < sh->nvars; ++i) {
    const char *v = sh->vars[i];
    size_t j = 0;
    while (j < name_len && v[j] == name_value[j])
      ++j;
    if (j == name_len && v[j] == '=') {
      char *copy = str_dup(name_value);
      if (copy != nullptr) {
        heap_free(sh->vars[i]);
        sh->vars[i] = copy;
      }
      return;
    }
  }
  if (sh->nvars == sh->varcap) {
    int next = sh->varcap == 0 ? 8 : sh->varcap * 2;
    auto **grown = static_cast<char **>(
        heap_realloc(sh->vars, sizeof(char *) * next));
    if (grown == nullptr)
      return;
    sh->vars = grown;
    sh->varcap = next;
  }
  char *copy = str_dup(name_value);
  if (copy != nullptr)
    sh->vars[sh->nvars++] = copy;
}

void shell_unset_var(Shell *sh, const char *name) {
  size_t name_len = str_len(name);
  for (int i = 0; i < sh->nvars; ++i) {
    const char *v = sh->vars[i];
    size_t j = 0;
    while (j < name_len && v[j] == name[j])
      ++j;
    if (j == name_len && v[j] == '=') {
      heap_free(sh->vars[i]);
      for (int k = i + 1; k < sh->nvars; ++k)
        sh->vars[k - 1] = sh->vars[k];
      --sh->nvars;
      return;
    }
  }
}

// Expand one raw word (quotes retained by the parser).  Returns
// a fresh string, or nullptr on unsupported expansion / OOM.
char *shell_expand(Shell *sh, const char *raw) {
  ShellBuf buf;
  const char *p = raw;
  if (p[0] == '~' && (p[1] == '\0' || p[1] == '/')) {
    const char *home = shell_var(sh, "HOME", 4);
    buf.puts(home != nullptr ? home : "/");
    ++p;
  }
  auto expand_dollar = [&](const char *&q) -> bool {
    // q points just past '$'.
    if (*q == '?') {
      buf.put_int(sh->last_status);
      ++q;
      return true;
    }
    if (*q == '$') {
      buf.put_int(proc_self_pid());
      ++q;
      return true;
    }
    if (*q == '!') {
      buf.put_int(sh->last_bg);
      ++q;
      return true;
    }
    if (*q == '(') {
      // Command substitution: find the matching close paren,
      // respecting quotes, escapes and nesting.
      const char *start = q + 1;
      const char *r = start;
      int depth = 1;
      while (*r != '\0' && depth > 0) {
        if (*r == '\'' || *r == '"') {
          char quote = *r++;
          while (*r != '\0' && *r != quote)
            ++r;
          if (*r == quote)
            ++r;
        } else if (*r == '\\' && r[1] != '\0') {
          r += 2;
        } else if (*r == '`') {
          ++r;
          while (*r != '\0' && *r != '`')
            ++r;
          if (*r == '`')
            ++r;
        } else {
          if (*r == '(')
            ++depth;
          else if (*r == ')' && --depth == 0)
            break;
          ++r;
        }
      }
      if (depth != 0)
        return false;
      auto *inner = static_cast<char *>(
          heap_alloc(static_cast<size_t>(r - start) + 1));
      if (inner == nullptr)
        return false;
      inline_memcpy(inner, start, static_cast<size_t>(r - start));
      inner[r - start] = '\0';
      char *captured = shell_capture(sh, inner);
      heap_free(inner);
      if (captured == nullptr)
        return false;
      buf.puts(captured);
      heap_free(captured);
      q = r + 1;
      return true;
    }
    if (*q == '{') {
      ++q;
      const char *start = q;
      while (*q != '\0' && *q != '}')
        ++q;
      if (*q != '}' || q == start)
        return false;
      const char *value = shell_var(sh, start, static_cast<size_t>(q - start));
      if (value != nullptr)
        buf.puts(value);
      ++q;
      return true;
    }
    if (shell_is_name_start(*q)) {
      const char *start = q;
      while (shell_is_name_char(*q))
        ++q;
      const char *value = shell_var(sh, start, static_cast<size_t>(q - start));
      if (value != nullptr)
        buf.puts(value);
      return true;
    }
    return false; // $*, $@, $1, ...: unsupported
  };
  while (*p != '\0') {
    if (*p == '\'') {
      ++p;
      while (*p != '\0' && *p != '\'')
        buf.putc(*p++);
      if (*p == '\'')
        ++p;
    } else if (*p == '"') {
      ++p;
      while (*p != '\0' && *p != '"') {
        if (*p == '\\' && (p[1] == '"' || p[1] == '\\' || p[1] == '$' ||
                           p[1] == '`')) {
          buf.putc(p[1]);
          p += 2;
        } else if (*p == '$') {
          ++p;
          if (!expand_dollar(p)) {
            heap_free(buf.data);
            return nullptr;
          }
        } else if (*p == '`') {
          const char *start = ++p;
          while (*p != '\0' && *p != '`')
            ++p;
          if (*p != '`') {
            heap_free(buf.data);
            return nullptr;
          }
          auto *inner = static_cast<char *>(
              heap_alloc(static_cast<size_t>(p - start) + 1));
          if (inner == nullptr) {
            heap_free(buf.data);
            return nullptr;
          }
          inline_memcpy(inner, start, static_cast<size_t>(p - start));
          inner[p - start] = '\0';
          char *captured = shell_capture(sh, inner);
          heap_free(inner);
          if (captured == nullptr) {
            heap_free(buf.data);
            return nullptr;
          }
          buf.puts(captured);
          heap_free(captured);
          ++p;
        } else {
          buf.putc(*p++);
        }
      }
      if (*p == '"')
        ++p;
    } else if (*p == '\\' && p[1] != '\0') {
      buf.putc(p[1]);
      p += 2;
    } else if (*p == '$') {
      ++p;
      if (!expand_dollar(p)) {
        heap_free(buf.data);
        return nullptr;
      }
    } else if (*p == '`') {
      const char *start = ++p;
      while (*p != '\0' && *p != '`')
        ++p;
      if (*p != '`') {
        heap_free(buf.data);
        return nullptr;
      }
      auto *inner = static_cast<char *>(
          heap_alloc(static_cast<size_t>(p - start) + 1));
      if (inner == nullptr) {
        heap_free(buf.data);
        return nullptr;
      }
      inline_memcpy(inner, start, static_cast<size_t>(p - start));
      inner[p - start] = '\0';
      char *captured = shell_capture(sh, inner);
      heap_free(inner);
      if (captured == nullptr) {
        heap_free(buf.data);
        return nullptr;
      }
      buf.puts(captured);
      heap_free(captured);
      ++p;
    } else {
      buf.putc(*p++);
    }
  }
  return buf.finish();
}

// --- parser ---------------------------------------------------------------

struct ShellParser {
  const char *p;
  Shell *sh;
  struct Pending {
    ShellRedir *redir;
    char delim[64];
    bool strip_tabs;
  };
  Pending pending[4];
  int npending = 0;
};

// End of one word starting at p: quotes, escapes, $(...) and
// `...` are part of the word even across spaces/operators.
const char *shell_scan_word(const char *p) {
  while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '|' &&
         *p != ';' && *p != '&' && *p != '<' && *p != '>' &&
         *p != '\n') {
    if (*p == '\'' || *p == '"') {
      char quote = *p++;
      while (*p != '\0' && *p != quote)
        ++p;
      if (*p == quote)
        ++p;
    } else if (*p == '\\' && p[1] != '\0') {
      p += 2;
    } else if (p[0] == '$' && p[1] == '(') {
      int depth = 0;
      while (*p != '\0') {
        if (*p == '\'' || *p == '"') {
          char quote = *p++;
          while (*p != '\0' && *p != quote)
            ++p;
          if (*p == quote)
            ++p;
          continue;
        }
        if (*p == '\\' && p[1] != '\0') {
          p += 2;
          continue;
        }
        if (*p == '(')
          ++depth;
        else if (*p == ')' && --depth == 0) {
          ++p;
          break;
        }
        ++p;
      }
    } else if (*p == '`') {
      ++p;
      while (*p != '\0' && *p != '`')
        ++p;
      if (*p == '`')
        ++p;
    } else {
      ++p;
    }
  }
  return p;
}

// Consume here-doc bodies after a newline: one body per pending
// << in order, each ending at a line equal to its delimiter.
bool shell_consume_heredocs(ShellParser *parser) {
  for (int i = 0; i < parser->npending; ++i) {
    auto &pending = parser->pending[i];
    ShellBuf body;
    for (;;) {
      const char *line = parser->p;
      if (*line == '\0')
        break;
      const char *eol = line;
      while (*eol != '\0' && *eol != '\n')
        ++eol;
      const char *cmp = line;
      if (pending.strip_tabs)
        while (*cmp == '\t')
          ++cmp;
      size_t cmp_len = static_cast<size_t>(eol - cmp);
      size_t delim_len = str_len(pending.delim);
      bool is_delim = cmp_len == delim_len;
      for (size_t k = 0; is_delim && k < delim_len; ++k)
        is_delim = cmp[k] == pending.delim[k];
      parser->p = *eol == '\n' ? eol + 1 : eol;
      if (is_delim)
        break;
      const char *text = line;
      if (pending.strip_tabs)
        while (*text == '\t')
          ++text;
      body.put(text, static_cast<size_t>(eol - text));
      body.putc('\n');
    }
    pending.redir->path = body.finish();
    if (pending.redir->path == nullptr)
      return false;
  }
  parser->npending = 0;
  return true;
}

void shell_skip_space(ShellParser *parser) {
  for (;;) {
    while (*parser->p == ' ' || *parser->p == '\t')
      ++parser->p;
    if (*parser->p == '#') {
      while (*parser->p != '\0' && *parser->p != '\n')
        ++parser->p;
      continue;
    }
    break;
  }
}

bool shell_stage_add_word(ShellStage *stage, const char *start, size_t len) {
  if (stage->argc + 2 > stage->cap) {
    int next = stage->cap == 0 ? 8 : stage->cap * 2;
    auto **grown = static_cast<char **>(
        heap_realloc(stage->argv, sizeof(char *) * next));
    if (grown == nullptr)
      return false;
    stage->argv = grown;
    stage->cap = next;
  }
  auto *word = static_cast<char *>(heap_alloc(len + 1));
  if (word == nullptr)
    return false;
  inline_memcpy(word, start, len);
  word[len] = '\0';
  stage->argv[stage->argc++] = word;
  stage->argv[stage->argc] = nullptr;
  return true;
}

bool shell_is_assign(const char *word) {
  if (!shell_is_name_start(word[0]))
    return false;
  size_t i = 1;
  while (shell_is_name_char(word[i]))
    ++i;
  return word[i] == '=';
}

// Parse one simple command into `stage`.  Stops at | ; && ||
// newline or end.  Returns false on a syntax error.
bool shell_parse_stage(ShellParser *parser, ShellStage *stage) {
  for (;;) {
    shell_skip_space(parser);
    const char *p = parser->p;
    if (*p == '\0' || *p == '|' || *p == ';' || *p == '\n' ||
        (p[0] == '&' && p[1] == '&'))
      return true;
    if (*p == '&' && p[1] == '>') {
      // &>file / &>>file: both streams to the file.
      if (stage->nredir + 2 > 8)
        return false;
      parser->p += 2;
      int kind = 1;
      if (*parser->p == '>') {
        kind = 2;
        ++parser->p;
      }
      shell_skip_space(parser);
      const char *start = parser->p;
      while (*parser->p != '\0' && *parser->p != ' ' && *parser->p != '\t' &&
             *parser->p != '|' && *parser->p != ';' && *parser->p != '&' &&
             *parser->p != '<' && *parser->p != '>' && *parser->p != '\n')
        ++parser->p;
      if (parser->p == start)
        return false;
      ShellRedir &r = stage->redirs[stage->nredir++];
      r.fd = 1;
      r.kind = kind;
      r.path = nullptr;
      auto *path = static_cast<char *>(
          heap_alloc(static_cast<size_t>(parser->p - start) + 1));
      if (path == nullptr)
        return false;
      inline_memcpy(path, start, static_cast<size_t>(parser->p - start));
      path[parser->p - start] = '\0';
      r.path = path;
      ShellRedir &r2 = stage->redirs[stage->nredir++];
      r2.fd = 2;
      r2.kind = 3;
      r2.path = nullptr;
      r2.dup_from = 1;
      continue;
    }
    if (*p == '&' || *p == ')')
      return true; // background terminator / end of subshell
    if (*p == '(') {
      if (stage->argc != 0 || stage->subshell != nullptr)
        return false;
      // Balanced (...) respecting quotes and nesting.
      const char *start = p + 1;
      const char *r = start;
      int depth = 1;
      while (*r != '\0' && depth > 0) {
        if (*r == '\'' || *r == '"') {
          char quote = *r++;
          while (*r != '\0' && *r != quote)
            ++r;
          if (*r == quote)
            ++r;
        } else if (*r == '\\' && r[1] != '\0') {
          r += 2;
        } else if (*r == '`') {
          ++r;
          while (*r != '\0' && *r != '`')
            ++r;
          if (*r == '`')
            ++r;
        } else {
          if (*r == '(')
            ++depth;
          else if (*r == ')' && --depth == 0)
            break;
          ++r;
        }
      }
      if (depth != 0)
        return false;
      auto *inner = static_cast<char *>(
          heap_alloc(static_cast<size_t>(r - start) + 1));
      if (inner == nullptr)
        return false;
      inline_memcpy(inner, start, static_cast<size_t>(r - start));
      inner[r - start] = '\0';
      stage->subshell = inner;
      parser->p = r + 1;
      continue;
    }
    // Redirection, optionally fd-prefixed: [n]< [n]> [n]>> [n]>&m
    {
      const char *q = p;
      int fd = -1;
      if (*q >= '0' && *q <= '9') {
        fd = 0;
        while (*q >= '0' && *q <= '9')
          fd = fd * 10 + (*q++ - '0');
      }
      if (*q == '<' || *q == '>') {
        if (stage->nredir >= 8)
          return false;
        bool out = *q == '>';
        ++q;
        int kind = out ? 1 : 0;
        if (out && *q == '>') {
          kind = 2;
          ++q;
        }
        if (!out && *q == '<') {
          // Here-document <<[-]DELIM; body follows the newline.
          ++q;
          bool strip_tabs = false;
          if (*q == '-') {
            strip_tabs = true;
            ++q;
          }
          if (*q == '<')
            return false; // <<< here-string: unsupported
          parser->p = q;
          shell_skip_space(parser);
          const char *start = parser->p;
          const char *end = shell_scan_word(start);
          if (end == start || parser->npending >= 4)
            return false;
          ShellRedir &hr = stage->redirs[stage->nredir];
          hr.fd = fd >= 0 ? fd : 0;
          hr.kind = 4;
          hr.path = nullptr;
          hr.dup_from = 1; // expand unless delimiter quoted
          auto &pending = parser->pending[parser->npending];
          pending.redir = &hr;
          pending.strip_tabs = strip_tabs;
          size_t di = 0;
          for (const char *d = start; d < end && di + 1 < sizeof(pending.delim);
               ++d) {
            if (*d == '\'' || *d == '"') {
              hr.dup_from = 0;
              continue;
            }
            if (*d == '\\' && d + 1 < end) {
              hr.dup_from = 0;
              ++d;
            }
            pending.delim[di++] = *d;
          }
          pending.delim[di] = '\0';
          if (di == 0)
            return false;
          ++parser->npending;
          ++stage->nredir;
          parser->p = end;
          continue;
        }
        ShellRedir &r = stage->redirs[stage->nredir];
        r.fd = fd >= 0 ? fd : (out ? 1 : 0);
        r.path = nullptr;
        r.dup_from = -1;
        if (*q == '&') {
          ++q;
          if (*q == '-') {
            r.kind = 3;
            r.dup_from = -2; // close
            ++q;
          } else if (*q >= '0' && *q <= '9') {
            int from = 0;
            while (*q >= '0' && *q <= '9')
              from = from * 10 + (*q++ - '0');
            r.kind = 3;
            r.dup_from = from;
          } else if (out) {
            // >&file means >file 2>&1 in this shell.
            if (stage->nredir + 2 > 8)
              return false;
            r.kind = kind;
            parser->p = q;
            shell_skip_space(parser);
            const char *start = parser->p;
            while (*parser->p != '\0' && *parser->p != ' ' &&
                   *parser->p != '\t' && *parser->p != '|' &&
                   *parser->p != ';' && *parser->p != '&' &&
                   *parser->p != '<' && *parser->p != '>' &&
                   *parser->p != '\n')
              ++parser->p;
            if (parser->p == start)
              return false;
            auto *path = static_cast<char *>(
                heap_alloc(static_cast<size_t>(parser->p - start) + 1));
            if (path == nullptr)
              return false;
            inline_memcpy(path, start,
                          static_cast<size_t>(parser->p - start));
            path[parser->p - start] = '\0';
            r.path = path;
            ++stage->nredir;
            ShellRedir &r2 = stage->redirs[stage->nredir++];
            r2.fd = 2;
            r2.kind = 3;
            r2.path = nullptr;
            r2.dup_from = 1;
            continue;
          } else {
            return false;
          }
          parser->p = q;
          ++stage->nredir;
          continue;
        }
        r.kind = kind;
        parser->p = q;
        shell_skip_space(parser);
        // The target is one word (quotes retained).
        const char *start = parser->p;
        parser->p = shell_scan_word(start);
        if (parser->p == start)
          return false;
        auto *path = static_cast<char *>(
            heap_alloc(static_cast<size_t>(parser->p - start) + 1));
        if (path == nullptr)
          return false;
        inline_memcpy(path, start, static_cast<size_t>(parser->p - start));
        path[parser->p - start] = '\0';
        r.path = path;
        ++stage->nredir;
        continue;
      }
    }
    if (stage->subshell != nullptr)
      return false; // word after ( ... )
    // A plain word: quotes and backslash retained for expansion.
    const char *start = p;
    p = shell_scan_word(p);
    if (p == start)
      return false;
    parser->p = p;
    // Assignment prefix (only before the command word).
    {
      size_t len = static_cast<size_t>(p - start);
      auto *probe = static_cast<char *>(heap_alloc(len + 1));
      if (probe == nullptr)
        return false;
      inline_memcpy(probe, start, len);
      probe[len] = '\0';
      bool assign = stage->argc == 0 && shell_is_assign(probe);
      if (assign) {
        auto **grown = static_cast<char **>(heap_realloc(
            stage->assign, sizeof(char *) * (stage->nassign + 1)));
        if (grown == nullptr) {
          heap_free(probe);
          return false;
        }
        stage->assign = grown;
        stage->assign[stage->nassign++] = probe;
        continue;
      }
      heap_free(probe);
    }
    if (!shell_stage_add_word(stage, start, static_cast<size_t>(p - start)))
      return false;
  }
}

bool shell_parse(Shell *sh, const char *command) {
  ShellParser parser{command, sh, {}, 0};
  for (;;) {
    shell_skip_space(&parser);
    if (*parser.p == '\0') {
      // Here-docs with no following newline have empty bodies.
      for (int i = 0; i < parser.npending; ++i)
        parser.pending[i].redir->path = str_dup("");
      parser.npending = 0;
      return true;
    }
    if (*parser.p == ';') {
      ++parser.p;
      continue;
    }
    if (*parser.p == '\n') {
      ++parser.p;
      if (!shell_consume_heredocs(&parser))
        return false;
      continue;
    }
    if (sh->npipes >= 16)
      return false;
    ShellPipeline &pipe = sh->pipes[sh->npipes];
    for (;;) {
      if (pipe.nstage >= 8)
        return false;
      ShellStage &stage = pipe.stages[pipe.nstage];
      if (!shell_parse_stage(&parser, &stage))
        return false;
      ++pipe.nstage;
      shell_skip_space(&parser);
      if (parser.p[0] == '|' && parser.p[1] != '|') {
        ++parser.p;
        continue;
      }
      break;
    }
    // An empty stage (e.g. "a | ; b") is a syntax error, except
    // a lone empty pipeline from a stray separator, handled by
    // the loop head.
    for (int i = 0; i < pipe.nstage; ++i)
      if (pipe.stages[i].argc == 0 && pipe.stages[i].nassign == 0 &&
          pipe.stages[i].nredir == 0 &&
          pipe.stages[i].subshell == nullptr)
        return false;
    ++sh->npipes;
    shell_skip_space(&parser);
    if (parser.p[0] == '&' && parser.p[1] == '&') {
      pipe.connector = 2;
      parser.p += 2;
    } else if (parser.p[0] == '|' && parser.p[1] == '|') {
      pipe.connector = 3;
      parser.p += 2;
    } else if (*parser.p == '&') {
      pipe.connector = 1;
      pipe.background = true;
      ++parser.p;
    } else if (*parser.p == ';') {
      pipe.connector = 1;
      ++parser.p;
    } else if (*parser.p == '\n') {
      pipe.connector = 1;
      ++parser.p;
      if (!shell_consume_heredocs(&parser))
        return false;
    } else if (*parser.p == '\0') {
      pipe.connector = 0;
      for (int i = 0; i < parser.npending; ++i)
        parser.pending[i].redir->path = str_dup("");
      parser.npending = 0;
      return true;
    } else {
      return false;
    }
  }
}

void shell_free(Shell *sh) {
  for (int i = 0; i < sh->npipes; ++i) {
    ShellPipeline &pipe = sh->pipes[i];
    for (int j = 0; j < pipe.nstage; ++j) {
      ShellStage &stage = pipe.stages[j];
      for (int k = 0; k < stage.argc; ++k)
        heap_free(stage.argv[k]);
      heap_free(stage.argv);
      for (int k = 0; k < stage.nassign; ++k)
        heap_free(stage.assign[k]);
      heap_free(stage.assign);
      for (int k = 0; k < stage.nredir; ++k)
        heap_free(stage.redirs[k].path);
      heap_free(stage.subshell);
    }
  }
  for (int i = 0; i < sh->nvars; ++i)
    heap_free(sh->vars[i]);
  heap_free(sh->vars);
}

char **current_envp() {
  auto &manager = internal::EnvironmentManager::get_instance();
  size_t count = manager.size();
  auto **envp = static_cast<char **>(heap_alloc(sizeof(char *) * (count + 1)));
  if (envp == nullptr)
    return nullptr;
  size_t i = 0;
  for (char **it = manager.begin(); it != manager.end(); ++it)
    envp[i++] = *it;
  envp[i] = nullptr;
  return envp;
}

void free_argv(char **argv, int argc) {
  for (int i = 0; i < argc; ++i)
    heap_free(argv[i]);
  heap_free(argv);
}

// Environment for one stage: process env, overridden by
// shell-local vars, overridden by assignment prefixes (already
// expanded NAME=value strings in `assigns`).
char **shell_stage_envp(Shell *sh, char **assigns, int nassign) {
  char **base = current_envp();
  if (base == nullptr)
    return nullptr;
  int count = 0;
  while (base[count] != nullptr)
    ++count;
  int cap = count + sh->nvars + nassign + 1;
  auto **envp = static_cast<char **>(heap_alloc(sizeof(char *) * cap));
  if (envp == nullptr) {
    heap_free(base);
    return nullptr;
  }
  int n = 0;
  auto put = [&](const char *entry) {
    size_t name_len = 0;
    while (entry[name_len] != '\0' && entry[name_len] != '=')
      ++name_len;
    for (int i = 0; i < n; ++i) {
      const char *v = envp[i];
      size_t j = 0;
      while (j < name_len && v[j] == entry[j])
        ++j;
      if (j == name_len && v[j] == '=') {
        envp[i] = const_cast<char *>(entry);
        return;
      }
    }
    envp[n++] = const_cast<char *>(entry);
  };
  for (int i = 0; i < count; ++i)
    put(base[i]);
  for (int i = 0; i < sh->nvars; ++i)
    put(sh->vars[i]);
  for (int i = 0; i < nassign; ++i)
    put(assigns[i]);
  envp[n] = nullptr;
  heap_free(base);
  return envp;
}

bool shell_is_builtin(const char *name) {
  return str_eq(name, "cd") || str_eq(name, "export") ||
         str_eq(name, "unset") || str_eq(name, "exit") ||
         str_eq(name, "true") || str_eq(name, "false") ||
         str_eq(name, ":") || str_eq(name, "echo") ||
         str_eq(name, "pwd") || str_eq(name, "wait") ||
         str_eq(name, "jobs");
}

// Run a builtin stage.  `out_fd` receives echo/pwd output.
// Returns the plain exit code; sets *want_exit for `exit`.
int shell_run_builtin(Shell *sh, char **argv, int argc, int out_fd,
                      bool in_pipeline, bool *want_exit) {
  const char *name = argv[0];
  if (str_eq(name, "true") || str_eq(name, ":"))
    return 0;
  if (str_eq(name, "false"))
    return 1;
  if (str_eq(name, "exit")) {
    *want_exit = true;
    if (argc < 2)
      return sh->last_status;
    int v = 0;
    bool any = false;
    for (const char *p = argv[1]; *p >= '0' && *p <= '9'; ++p) {
      v = v * 10 + (*p - '0');
      any = true;
    }
    return any ? (v & 0xff) : 2;
  }
  if (str_eq(name, "echo")) {
    int i = 1;
    bool newline = true;
    if (i < argc && str_eq(argv[i], "-n")) {
      newline = false;
      ++i;
    }
    ShellBuf buf;
    for (; i < argc; ++i) {
      if (i > 1 && !(i == 2 && !newline))
        buf.putc(' ');
      buf.puts(argv[i]);
    }
    if (newline)
      buf.putc('\n');
    if (buf.data != nullptr && buf.len > 0)
      fd_write(out_fd, buf.data, buf.len);
    heap_free(buf.data);
    return 0;
  }
  if (str_eq(name, "pwd")) {
    char *visible = visible_path_dup(cwd());
    ShellBuf buf;
    buf.puts(visible != nullptr ? visible : cwd());
    buf.putc('\n');
    fd_write(out_fd, buf.data, buf.len);
    heap_free(buf.data);
    heap_free(visible);
    return 0;
  }
  if (str_eq(name, "cd")) {
    const char *target = argc >= 2 ? argv[1] : shell_var(sh, "HOME", 4);
    if (target == nullptr)
      target = "/";
    if (in_pipeline) {
      // Subshell: validate only, do not move the parent shell.
      StatResult st;
      if (stat_at(AT_FDCWD_VALUE, target, &st) != 0)
        return 1;
      return (st.mode & 0170000) == 0040000 ? 0 : 1;
    }
    return chdir_path(target) == 0 ? 0 : 1;
  }
  if (str_eq(name, "export")) {
    if (in_pipeline)
      return 0;
    for (int i = 1; i < argc; ++i)
      if (shell_is_assign(argv[i]))
        shell_set_var(sh, argv[i]);
    return 0;
  }
  if (str_eq(name, "jobs")) {
    ShellBuf buf;
    for (int i = 0; i < sh->njobs; ++i) {
      buf.putc('[');
      buf.put_int(i + 1);
      buf.puts(sh->jobs[i].done ? "] done " : "] running ");
      buf.put_int(static_cast<int>(sh->jobs[i].id));
      buf.putc('\n');
    }
    if (buf.data != nullptr && buf.len > 0)
      fd_write(out_fd, buf.data, buf.len);
    heap_free(buf.data);
    return 0;
  }
  if (str_eq(name, "wait")) {
    int wanted = -1;
    if (argc >= 2) {
      wanted = 0;
      for (const char *q = argv[1]; *q >= '0' && *q <= '9'; ++q)
        wanted = wanted * 10 + (*q - '0');
    }
    int status = 0;
    bool found = false;
    for (int i = 0; i < sh->njobs; ++i) {
      ShellJob &job = sh->jobs[i];
      if (wanted >= 0 && static_cast<int>(job.id) != wanted &&
          i + 1 != wanted)
        continue;
      found = true;
      if (!job.joined && job.thread != nullptr) {
        ::WaitForSingleObject(job.thread, 0xFFFFFFFFu);
        ::CloseHandle(job.thread);
        job.thread = nullptr;
        job.joined = true;
      }
      status = job.status;
    }
    return found ? status : 127;
  }
  if (str_eq(name, "unset")) {
    if (!in_pipeline)
      for (int i = 1; i < argc; ++i)
        shell_unset_var(sh, argv[i]);
    return 0;
  }
  return 127;
}

// --- pathname expansion (glob) -------------------------------------
bool shell_has_glob(const char *raw) {
  for (const char *p = raw; *p != '\0'; ++p) {
    if (*p == '\'' || *p == '"') {
      char quote = *p++;
      while (*p != '\0' && *p != quote)
        ++p;
      if (*p == '\0')
        return false;
    } else if (*p == '\\' && p[1] != '\0') {
      ++p;
    } else if (*p == '*' || *p == '?' || *p == '[') {
      return true;
    }
  }
  return false;
}

bool shell_glob_match(const char *pat, const char *name) {
  if (name[0] == '.' && pat[0] != '.')
    return false; // dotfiles need an explicit leading dot
  while (*pat != '\0') {
    if (*pat == '*') {
      while (*pat == '*')
        ++pat;
      if (*pat == '\0')
        return true;
      for (const char *t = name;; ++t) {
        if (shell_glob_match(pat, t))
          return true;
        if (*t == '\0')
          return false;
      }
    }
    if (*name == '\0')
      return false;
    if (*pat == '?') {
      ++pat;
      ++name;
    } else if (*pat == '[') {
      const char *q = pat + 1;
      bool negate = *q == '!' || *q == '^';
      if (negate)
        ++q;
      bool matched = false;
      bool first = true;
      while (*q != '\0' && (*q != ']' || first)) {
        first = false;
        if (q[1] == '-' && q[2] != ']' && q[2] != '\0') {
          matched = matched || (*name >= q[0] && *name <= q[2]);
          q += 3;
        } else {
          matched = matched || *name == *q;
          ++q;
        }
      }
      if (*q != ']' || matched == negate)
        return false;
      pat = q + 1;
      ++name;
    } else if (*pat == '\\' && pat[1] != '\0') {
      if (*name != pat[1])
        return false;
      pat += 2;
      ++name;
    } else {
      if (*name != *pat)
        return false;
      ++pat;
      ++name;
    }
  }
  return *name == '\0';
}

int shell_str_cmp(const char *a, const char *b) {
  while (*a != '\0' && *a == *b) {
    ++a;
    ++b;
  }
  return static_cast<unsigned char>(*a) - static_cast<unsigned char>(*b);
}

// Expand one glob pattern component-wise.  Returns a sorted
// array (count in *count_out) or nullptr when nothing matches
// (caller keeps the literal word, per POSIX).
char **shell_glob(const char *pattern, int *count_out) {
  // Current path prefixes; start with "" (relative) or "/".
  char **paths = static_cast<char **>(heap_alloc(sizeof(char *)));
  if (paths == nullptr)
    return nullptr;
  paths[0] = str_dup(pattern[0] == '/' ? "/" : "");
  int npaths = 1;
  const char *p = pattern[0] == '/' ? pattern + 1 : pattern;
  while (*p != '\0') {
    const char *slash = p;
    while (*slash != '\0' && *slash != '/')
      ++slash;
    auto *component = static_cast<char *>(
        heap_alloc(static_cast<size_t>(slash - p) + 1));
    if (component == nullptr)
      break;
    inline_memcpy(component, p, static_cast<size_t>(slash - p));
    component[slash - p] = '\0';
    bool is_glob = false;
    for (const char *q = component; *q != '\0'; ++q)
      is_glob = is_glob || *q == '*' || *q == '?' || *q == '[';
    char **next = nullptr;
    int nnext = 0, capnext = 0;
    auto push = [&](char *path) {
      if (nnext == capnext) {
        int cap = capnext == 0 ? 8 : capnext * 2;
        auto **grown = static_cast<char **>(
            heap_realloc(next, sizeof(char *) * cap));
        if (grown == nullptr) {
          heap_free(path);
          return;
        }
        next = grown;
        capnext = cap;
      }
      next[nnext++] = path;
    };
    for (int i = 0; i < npaths; ++i) {
      if (!is_glob) {
        ShellBuf buf;
        buf.puts(paths[i]);
        if (paths[i][0] != '\0' && paths[i][str_len(paths[i]) - 1] != '/')
          buf.putc('/');
        buf.puts(component);
        push(buf.finish());
        continue;
      }
      const char *dir = paths[i][0] != '\0' ? paths[i] : ".";
      auto opened = dir_open(dir);
      if (!opened.has_value())
        continue;
      const DirEntry *entry;
      while ((entry = dir_read(opened.value())) != nullptr) {
        if (str_eq(entry->name, ".") || str_eq(entry->name, ".."))
          continue;
        if (!shell_glob_match(component, entry->name))
          continue;
        ShellBuf buf;
        buf.puts(paths[i]);
        if (paths[i][0] != '\0' && paths[i][str_len(paths[i]) - 1] != '/')
          buf.putc('/');
        buf.puts(entry->name);
        push(buf.finish());
      }
      dir_close(opened.value());
    }
    heap_free(component);
    for (int i = 0; i < npaths; ++i)
      heap_free(paths[i]);
    heap_free(paths);
    paths = next;
    npaths = nnext;
    if (npaths == 0) {
      heap_free(paths);
      return nullptr;
    }
    p = *slash == '/' ? slash + 1 : slash;
  }
  // Keep only paths that exist; sort.
  int kept = 0;
  for (int i = 0; i < npaths; ++i) {
    StatResult st;
    if (stat_at(AT_FDCWD_VALUE, paths[i], &st) == 0)
      paths[kept++] = paths[i];
    else
      heap_free(paths[i]);
  }
  if (kept == 0) {
    heap_free(paths);
    return nullptr;
  }
  for (int i = 0; i < kept; ++i)
    for (int j = i + 1; j < kept; ++j)
      if (shell_str_cmp(paths[i], paths[j]) > 0) {
        char *tmp = paths[i];
        paths[i] = paths[j];
        paths[j] = tmp;
      }
  *count_out = kept;
  return paths;
}

// Expand a stage's argv and assignments.  On success argv_out
// is a fresh NULL-terminated array of fresh strings.
bool shell_expand_stage(Shell *sh, ShellStage *stage, char ***argv_out,
                        int *argc_out, char ***assign_out) {
  char **argv = nullptr;
  int n = 0, cap = 0;
  auto push = [&](char *word) -> bool {
    if (n + 2 > cap) {
      int next = cap == 0 ? 8 : cap * 2;
      auto **grown = static_cast<char **>(
          heap_realloc(argv, sizeof(char *) * next));
      if (grown == nullptr)
        return false;
      argv = grown;
      cap = next;
    }
    argv[n++] = word;
    argv[n] = nullptr;
    return true;
  };
  for (int i = 0; i < stage->argc; ++i) {
    char *expanded = shell_expand(sh, stage->argv[i]);
    if (expanded == nullptr) {
      free_argv(argv, n);
      return false;
    }
    if (expanded[0] == '\0' && stage->argv[i][0] == '$') {
      heap_free(expanded);
      continue;
    }
    if (shell_has_glob(stage->argv[i])) {
      int matches = 0;
      char **globbed = shell_glob(expanded, &matches);
      if (globbed != nullptr) {
        heap_free(expanded);
        for (int k = 0; k < matches; ++k)
          if (!push(globbed[k])) {
            for (int m = k + 1; m < matches; ++m)
              heap_free(globbed[m]);
            heap_free(globbed);
            free_argv(argv, n);
            return false;
          }
        heap_free(globbed);
        continue;
      }
    }
    if (!push(expanded)) {
      heap_free(expanded);
      free_argv(argv, n);
      return false;
    }
  }
  if (argv == nullptr) {
    argv = static_cast<char **>(heap_alloc(sizeof(char *)));
    if (argv == nullptr)
      return false;
    argv[0] = nullptr;
  }
  auto **assigns = static_cast<char **>(
      heap_alloc(sizeof(char *) * (stage->nassign + 1)));
  if (assigns == nullptr) {
    free_argv(argv, n);
    return false;
  }
  for (int i = 0; i < stage->nassign; ++i) {
    const char *raw = stage->assign[i];
    size_t name_len = 0;
    while (raw[name_len] != '=')
      ++name_len;
    char *value = shell_expand(sh, raw + name_len + 1);
    if (value == nullptr) {
      free_argv(argv, n);
      free_argv(assigns, i);
      return false;
    }
    ShellBuf buf;
    buf.put(raw, name_len + 1);
    buf.puts(value);
    heap_free(value);
    assigns[i] = buf.finish();
    if (assigns[i] == nullptr) {
      free_argv(argv, n);
      free_argv(assigns, i);
      return false;
    }
  }
  assigns[stage->nassign] = nullptr;
  *argv_out = argv;
  *argc_out = n;
  *assign_out = assigns;
  return true;
}

// Temp file fd for here-doc bodies and command capture.
// Path (for unlink) is written to path_out when non-null.
int shell_temp_fd(char *path_out, size_t path_cap) {
  char dir[512];
  if (temp_dir_path(dir, sizeof(dir)) == nullptr)
    return -1;
  static volatile int32_t counter = 0;
  for (int attempt = 0; attempt < 64; ++attempt) {
    int n = InterlockedIncrement(&counter);
    ShellBuf buf;
    buf.puts(dir);
    buf.puts("/.wince-shell-");
    buf.put_int(static_cast<int>(::GetTickCount()));
    buf.putc('-');
    buf.put_int(n);
    buf.puts(".tmp");
    char *path = buf.finish();
    if (path == nullptr)
      return -1;
    auto opened = fd_open_flags(AT_FDCWD_VALUE, path,
                                O_RDWR_V | O_CREAT_V | O_EXCL_V);
    if (opened.has_value()) {
      if (path_out != nullptr && str_len(path) + 1 <= path_cap)
        str_copy(path_out, path, path_cap);
      heap_free(path);
      return opened.value();
    }
    heap_free(path);
  }
  return -1;
}

void shell_temp_unlink(const char *path) {
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved != nullptr) {
    unlink_resolved(resolved);
    heap_free(resolved);
  }
}

// Here-doc body expansion: $VAR/${VAR}/$?/$$/$!/$(...) and
// backquotes, \$ \` \\ escapes; quotes are literal text.
char *shell_expand_heredoc(Shell *sh, const char *body) {
  ShellBuf buf;
  for (const char *p = body; *p != '\0';) {
    if (*p == '\\' && (p[1] == '$' || p[1] == '`' || p[1] == '\\')) {
      buf.putc(p[1]);
      p += 2;
    } else if (*p == '$' || *p == '`') {
      // Reuse word expansion on a one-token raw word.
      const char *end = shell_scan_word(p);
      if (end == p) {
        buf.putc(*p++);
        continue;
      }
      auto *raw = static_cast<char *>(
          heap_alloc(static_cast<size_t>(end - p) + 1));
      if (raw == nullptr) {
        heap_free(buf.data);
        return nullptr;
      }
      inline_memcpy(raw, p, static_cast<size_t>(end - p));
      raw[end - p] = '\0';
      char *expanded = shell_expand(sh, raw);
      heap_free(raw);
      if (expanded == nullptr) {
        heap_free(buf.data);
        return nullptr;
      }
      buf.puts(expanded);
      heap_free(expanded);
      p = end;
    } else {
      buf.putc(*p++);
    }
  }
  return buf.finish();
}

// Materialise a here-doc redirection as a rewound temp fd.
int shell_heredoc_fd(Shell *sh, ShellRedir &redir, char *path_out,
                     size_t path_cap) {
  const char *body = redir.path != nullptr ? redir.path : "";
  char *text = nullptr;
  if (redir.dup_from == 1) {
    text = shell_expand_heredoc(sh, body);
    if (text == nullptr)
      return -1;
    body = text;
  }
  int fd = shell_temp_fd(path_out, path_cap);
  if (fd >= 0) {
    size_t len = str_len(body);
    size_t done = 0;
    while (done < len) {
      auto wrote = fd_write(fd, body + done, len - done);
      if (wrote.error != 0 || wrote.value == 0)
        break;
      done += wrote.value;
    }
    fd_seek(fd, 0, 0);
  }
  heap_free(text);
  return fd;
}

struct ShellSubshellRun {
  char *command = nullptr;
  int in_fd = -1;
  int out_fd = -1;
  char **assigns = nullptr;
  int nassign = 0;
  Shell *parent = nullptr;
  int status = 0;
  HANDLE thread = nullptr;
  // Redirection fds owned by this stage (here-doc / file):
  // closed by the thread after the subshell finishes, and the
  // here-doc temp file unlinked then (not before: the inner
  // command reads it through the fd).
  int owned_in = -1;
  int owned_out = -1;
  char *heredoc_path = nullptr;
};

DWORD shell_subshell_thread(void *param) {
  auto *run = static_cast<ShellSubshellRun *>(param);
  int wait_status = shell_execute2(run->command, run->in_fd,
                                   run->out_fd, run->parent,
                                   run->assigns, run->nassign);
  run->status = (wait_status >> 8) & 0xff;
  if (run->owned_in >= 0)
    fd_close(run->owned_in);
  if (run->owned_out >= 0)
    fd_close(run->owned_out);
  if (run->heredoc_path != nullptr) {
    shell_temp_unlink(run->heredoc_path);
    heap_free(run->heredoc_path);
    run->heredoc_path = nullptr;
  }
  return 0;
}

// Execute one pipeline.  `in_fd` attaches to the first stage's
// stdin, `out_fd` to the last stage's stdout; -1 for system().
// Returns the plain exit code of the last stage.
int shell_run_pipeline(Shell *sh, ShellPipeline *pipe, int in_fd,
                       int out_fd, bool *want_exit) {
  int n = pipe->nstage;
  // Pipe pairs between stages.
  int pairs[7][2];
  for (int i = 0; i < n - 1; ++i) {
    pairs[i][0] = pairs[i][1] = -1;
    if (sock_socketpair == nullptr ||
        sock_socketpair(AF_UNIX_V, SOCK_STREAM_V, 0, pairs[i]) != 0) {
      for (int j = 0; j < i; ++j) {
        fd_close(pairs[j][0]);
        fd_close(pairs[j][1]);
      }
      return 1;
    }
  }
  int32_t pids[8] = {};
  int stage_status[8] = {};
  bool stage_done[8] = {};
  ShellSubshellRun *subshells[8] = {};
  // Here-doc temp files handed to spawned stages: the child
  // reopens the path from its spawn descriptor at startup, so
  // unlinking right after proc_spawn races that open (the
  // child then reads EOF from the default stdin and exits 0
  // with no output).  Unlink only after every stage is waited.
  char *heredoc_cleanup[64] = {};
  int nheredoc_cleanup = 0;
  for (int i = 0; i < n; ++i) {
    ShellStage *stage = &pipe->stages[i];
    char **argv = nullptr;
    char **assigns = nullptr;
    int argc = 0;
    if (!shell_expand_stage(sh, stage, &argv, &argc, &assigns)) {
      stage_status[i] = 2;
      stage_done[i] = true;
      continue;
    }
    // Assignment-only command: sets shell variables.  A
    // subshell stage also expands to argc == 0 (its command is
    // the inner text, not words) and must not be swallowed
    // here: `(cd dir && pwd)` ran nothing and reported 0.
    if (argc == 0 && stage->subshell == nullptr) {
      if (n == 1)
        for (int k = 0; k < stage->nassign; ++k)
          shell_set_var(sh, assigns[k]);
      stage_status[i] = 0;
      stage_done[i] = true;
      free_argv(argv, argc);
      free_argv(assigns, stage->nassign);
      continue;
    }
    if (stage->subshell != nullptr) {
      // Subshell stage: isolated vars/cwd via shell_execute2.
      // In a pipeline it runs on a thread so upstream/downstream
      // stages flow concurrently; alone it runs inline.
      int sub_in = i > 0 ? pairs[i - 1][0] : in_fd;
      int sub_out = i < n - 1 ? pairs[i][1] : out_fd;
      int owned_in = -1, owned_out = -1;
      char heredoc_path[640] = {};
      for (int r = 0; r < stage->nredir; ++r) {
        ShellRedir &redir = stage->redirs[r];
        if (redir.kind == 4) {
          int fd = shell_heredoc_fd(sh, redir, heredoc_path,
                                    sizeof(heredoc_path));
          if (fd >= 0) {
            if (owned_in >= 0)
              fd_close(owned_in);
            owned_in = fd;
            sub_in = fd;
          }
        } else if (redir.kind == 3 && redir.fd == 1 &&
                   redir.dup_from >= 0) {
          sub_out = redir.dup_from;
        } else if (redir.kind != 3 && (redir.fd == 0 || redir.fd == 1)) {
          char *path = shell_expand(sh, redir.path);
          if (path == nullptr)
            continue;
          int flags = redir.kind == 0
                          ? O_RDONLY_V
                          : (O_WRONLY_V | O_CREAT_V |
                             (redir.kind == 2 ? O_APPEND_V : O_TRUNC_V));
          auto opened = fd_open_flags(AT_FDCWD_VALUE, path, flags);
          heap_free(path);
          if (opened.has_value()) {
            if (redir.fd == 0) {
              if (owned_in >= 0)
                fd_close(owned_in);
              owned_in = opened.value();
              sub_in = owned_in;
            } else {
              if (owned_out >= 0)
                fd_close(owned_out);
              owned_out = opened.value();
              sub_out = owned_out;
            }
          }
        }
        // fd-2 redirection of a subshell is not applied (stated
        // limit in the shell header comment).
      }
      if (n == 1) {
        int wait_status = shell_execute2(stage->subshell, sub_in,
                                         sub_out, sh, assigns,
                                         stage->nassign);
        stage_status[i] = (wait_status >> 8) & 0xff;
        stage_done[i] = true;
        if (owned_in >= 0)
          fd_close(owned_in);
        if (owned_out >= 0)
          fd_close(owned_out);
        if (heredoc_path[0] != '\0')
          shell_temp_unlink(heredoc_path);
        free_argv(argv, argc);
        free_argv(assigns, stage->nassign);
        continue;
      }
      auto *run = static_cast<ShellSubshellRun *>(
          heap_alloc(sizeof(ShellSubshellRun)));
      if (run == nullptr) {
        stage_status[i] = 1;
        stage_done[i] = true;
        free_argv(argv, argc);
        free_argv(assigns, stage->nassign);
        continue;
      }
      *run = ShellSubshellRun{};
      run->command = str_dup(stage->subshell);
      run->in_fd = sub_in;
      run->out_fd = sub_out;
      run->assigns = assigns;
      run->nassign = stage->nassign;
      run->parent = sh;
      run->owned_in = owned_in;
      run->owned_out = owned_out;
      run->heredoc_path =
          heredoc_path[0] != '\0' ? str_dup(heredoc_path) : nullptr;
      DWORD tid = 0;
      run->thread = ::CreateThread(nullptr, 256 * 1024,
                                   &shell_subshell_thread, run, 0,
                                   &tid);
      subshells[i] = run;
      free_argv(argv, argc);
      if (run->thread == nullptr) {
        stage_status[i] = 1;
        stage_done[i] = true;
      }
      continue;
    }
    bool builtin = shell_is_builtin(argv[0]);
    // Pre-validate redirections in the parent: a failing
    // redirection is status 1 and the command does not run
    // (but output files are still created/truncated, as a
    // shell does before exec).
    bool redir_ok = true;
    for (int r = 0; r < stage->nredir && redir_ok; ++r) {
      ShellRedir &redir = stage->redirs[r];
      if (redir.kind == 3 || redir.kind == 4)
        continue;
      char *path = shell_expand(sh, redir.path);
      if (path == nullptr) {
        redir_ok = false;
        break;
      }
      int flags = redir.kind == 0
                      ? O_RDONLY_V
                      : (O_WRONLY_V | O_CREAT_V |
                         (redir.kind == 2 ? O_APPEND_V : O_TRUNC_V));
      auto probe = fd_open_flags(AT_FDCWD_VALUE, path, flags);
      heap_free(path);
      if (!probe.has_value())
        redir_ok = false;
      else
        fd_close(probe.value());
    }
    if (!redir_ok) {
      stage_status[i] = 1;
      stage_done[i] = true;
      free_argv(argv, argc);
      free_argv(assigns, stage->nassign);
      continue;
    }
    if (builtin) {
      // Output target: explicit fd-1 redirection wins, then the
      // pipeline/popen end, then our own stdout.
      int builtin_out = 1;
      int owned_out = -1;
      for (int r = 0; r < stage->nredir; ++r) {
        ShellRedir &redir = stage->redirs[r];
        if (redir.fd == 1 && redir.kind != 3) {
          char *path = shell_expand(sh, redir.path);
          if (path != nullptr) {
            auto opened = fd_open_flags(
                AT_FDCWD_VALUE, path,
                O_WRONLY_V | O_CREAT_V |
                    (redir.kind == 2 ? O_APPEND_V : O_TRUNC_V));
            heap_free(path);
            if (opened.has_value()) {
              if (owned_out >= 0)
                fd_close(owned_out);
              owned_out = opened.value();
              builtin_out = owned_out;
            }
          }
        } else if (redir.fd == 1 && redir.kind == 3 && redir.dup_from >= 0) {
          builtin_out = redir.dup_from;
        }
      }
      if (owned_out < 0 && i < n - 1)
        builtin_out = pairs[i][1];
      else if (owned_out < 0 && out_fd >= 0 && i == n - 1)
        builtin_out = out_fd;
      stage_status[i] = shell_run_builtin(sh, argv, argc, builtin_out, n > 1,
                                          want_exit);
      stage_done[i] = true;
      if (owned_out >= 0)
        fd_close(owned_out);
      free_argv(argv, argc);
      free_argv(assigns, stage->nassign);
      continue;
    }
    SpawnFileActions actions{};
    spawn_actions_init(&actions);
    if (i > 0)
      spawn_actions_adddup2(&actions, pairs[i - 1][0], 0);
    else if (in_fd >= 0)
      spawn_actions_adddup2(&actions, in_fd, 0);
    if (i < n - 1)
      spawn_actions_adddup2(&actions, pairs[i][1], 1);
    else if (out_fd >= 0)
      spawn_actions_adddup2(&actions, out_fd, 1);
    int heredoc_fds[8];
    char heredoc_paths[8][640];
    int nheredoc = 0;
    for (int r = 0; r < stage->nredir; ++r) {
      ShellRedir &redir = stage->redirs[r];
      if (redir.kind == 4) {
        heredoc_paths[nheredoc][0] = '\0';
        int fd = shell_heredoc_fd(sh, redir, heredoc_paths[nheredoc],
                                  sizeof(heredoc_paths[nheredoc]));
        if (fd >= 0) {
          heredoc_fds[nheredoc++] = fd;
          spawn_actions_adddup2(&actions, fd, redir.fd);
        }
      } else if (redir.kind == 3) {
        if (redir.dup_from == -2)
          spawn_actions_addclose(&actions, redir.fd);
        else
          spawn_actions_adddup2(&actions, redir.dup_from, redir.fd);
      } else {
        char *path = shell_expand(sh, redir.path);
        if (path == nullptr)
          continue;
        int flags = redir.kind == 0
                        ? O_RDONLY_V
                        : (O_WRONLY_V | O_CREAT_V |
                           (redir.kind == 2 ? O_APPEND_V : O_TRUNC_V));
        spawn_actions_addopen(&actions, redir.fd, path, flags, 0666);
        heap_free(path);
      }
    }
    // Close the pipe ends this stage does not use, in the child.
    for (int j = 0; j < n - 1; ++j) {
      if (j != i - 1)
        spawn_actions_addclose(&actions, pairs[j][0]);
      if (j != i)
        spawn_actions_addclose(&actions, pairs[j][1]);
    }
    char **envp = shell_stage_envp(sh, assigns, stage->nassign);
    int32_t pid = 0;
    int rc = proc_spawn(&pid, argv[0], &actions, nullptr, argv, envp, true);
    spawn_actions_destroy(&actions);
    for (int h = 0; h < nheredoc; ++h) {
      fd_close(heredoc_fds[h]);
      // Defer the unlink until after the waits below (see
      // heredoc_cleanup): the child opens this path itself.
      if (heredoc_paths[h][0] != '\0' &&
          nheredoc_cleanup < 64)
        heredoc_cleanup[nheredoc_cleanup++] =
            str_dup(heredoc_paths[h]);
    }
    heap_free(envp);
    free_argv(argv, argc);
    free_argv(assigns, stage->nassign);
    if (rc != 0) {
      stage_status[i] = rc == ENOENT ? 127 : 126;
      stage_done[i] = true;
    } else {
      pids[i] = pid;
    }
  }
  // Parent closes every pipe end; children hold theirs through
  // the descriptor proxy.  Closing the write ends is what gives
  // downstream stages EOF.
  for (int i = 0; i < n - 1; ++i) {
    fd_close(pairs[i][0]);
    fd_close(pairs[i][1]);
  }
  for (int i = 0; i < n; ++i) {
    if (subshells[i] != nullptr) {
      if (subshells[i]->thread != nullptr) {
        ::WaitForSingleObject(subshells[i]->thread, 0xFFFFFFFFu);
        ::CloseHandle(subshells[i]->thread);
      }
      if (!stage_done[i]) {
        stage_status[i] = subshells[i]->status;
        stage_done[i] = true;
      }
      if (subshells[i]->thread == nullptr) {
        // Thread never ran: its cleanup did not happen.
        if (subshells[i]->owned_in >= 0)
          fd_close(subshells[i]->owned_in);
        if (subshells[i]->owned_out >= 0)
          fd_close(subshells[i]->owned_out);
        if (subshells[i]->heredoc_path != nullptr) {
          shell_temp_unlink(subshells[i]->heredoc_path);
          heap_free(subshells[i]->heredoc_path);
        }
      }
      heap_free(subshells[i]->command);
      free_argv(subshells[i]->assigns, subshells[i]->nassign);
      heap_free(subshells[i]);
      continue;
    }
    if (stage_done[i])
      continue;
    int status = 0;
    int error = 0;
    int32_t waited = proc_waitpid(pids[i], &status, 0, &error);
    if (waited < 0)
      stage_status[i] = 1;
    else if ((status & 0x7f) == 0)
      stage_status[i] = (status >> 8) & 0xff;
    else
      stage_status[i] = 128 + (status & 0x7f);
  }
  for (int h = 0; h < nheredoc_cleanup; ++h) {
    shell_temp_unlink(heredoc_cleanup[h]);
    heap_free(heredoc_cleanup[h]);
  }
  return stage_status[n - 1];
}

struct ShellBgRun {
  ShellJob *job = nullptr;
};

DWORD shell_bg_thread(void *param) {
  auto *run = static_cast<ShellBgRun *>(param);
  ShellJob *job = run->job;
  auto *job_shell = static_cast<Shell *>(job->job_shell);
  bool want_exit = false;
  job->status = shell_run_pipeline(job_shell, job->pipe, job->in_fd,
                                   job->out_fd, &want_exit);
  job->done = true;
  heap_free(run);
  return 0;
}

void shell_copy_state(Shell *dst, Shell *src) {
  if (src == nullptr)
    return;
  dst->last_status = src->last_status;
  dst->last_bg = src->last_bg;
  for (int i = 0; i < src->nvars; ++i)
    shell_set_var(dst, src->vars[i]);
}

// Execute a whole command line; returns a wait-status encoding.
// `parent` (subshell / command substitution / background) seeds
// variables and $?/$!; mutations stay in this shell.  `assigns`
// are expanded NAME=value prefixes for a subshell stage.
int shell_execute2(const char *command, int in_fd, int out_fd,
                   Shell *parent, char **assigns, int nassign) {
  Shell sh{};
  shell_copy_state(&sh, parent);
  for (int i = 0; i < nassign; ++i)
    shell_set_var(&sh, assigns[i]);
  if (!shell_parse(&sh, command)) {
    shell_free(&sh);
    return 2 << 8;
  }
  // A shell is a subshell: cd inside must not move the caller.
  char *saved_cwd = str_dup(cwd());
  bool want_exit = false;
  int status = 0;
  for (int i = 0; i < sh.npipes && !want_exit; ++i) {
    ShellPipeline *pipe = &sh.pipes[i];
    if (pipe->background && sh.njobs < 16) {
      // Background pipeline on its own thread with a snapshot of
      // the shell state; the next pipeline runs immediately and
      // $? is 0, as in a shell.  Jobs are joined by `wait` or
      // before this shell returns (no thread outlives the Shell
      // that owns the parsed pipeline).
      auto *job_shell = static_cast<Shell *>(heap_alloc(sizeof(Shell)));
      auto *run = static_cast<ShellBgRun *>(heap_alloc(sizeof(ShellBgRun)));
      if (job_shell != nullptr && run != nullptr) {
        *job_shell = Shell{};
        shell_copy_state(job_shell, &sh);
        ShellJob &job = sh.jobs[sh.njobs];
        job = ShellJob{};
        job.job_shell = job_shell;
        job.pipe = pipe;
        job.in_fd = in_fd;
        job.out_fd = out_fd;
        run->job = &job;
        DWORD tid = 0;
        job.thread = ::CreateThread(nullptr, 256 * 1024,
                                    &shell_bg_thread, run, 0, &tid);
        if (job.thread != nullptr) {
          job.id = tid;
          sh.last_bg = static_cast<int>(tid);
          ++sh.njobs;
          status = 0;
          sh.last_status = 0;
          continue;
        }
        heap_free(run);
        shell_free(job_shell);
        heap_free(job_shell);
      } else {
        heap_free(job_shell);
        heap_free(run);
      }
      // Thread creation failed: fall through and run inline.
    }
    status = shell_run_pipeline(&sh, pipe, in_fd, out_fd, &want_exit);
    sh.last_status = status;
    int connector = pipe->connector;
    if (connector == 2 && status != 0) {
      while (i + 1 < sh.npipes && sh.pipes[i].connector == 2)
        ++i;
    } else if (connector == 3 && status == 0) {
      while (i + 1 < sh.npipes && sh.pipes[i].connector == 3)
        ++i;
    }
  }
  for (int i = 0; i < sh.njobs; ++i) {
    ShellJob &job = sh.jobs[i];
    if (!job.joined && job.thread != nullptr) {
      ::WaitForSingleObject(job.thread, 0xFFFFFFFFu);
      ::CloseHandle(job.thread);
      job.thread = nullptr;
      job.joined = true;
    }
    if (job.job_shell != nullptr) {
      auto *job_shell = static_cast<Shell *>(job.job_shell);
      // Only the snapshot variables are owned; pipes are the
      // parent shell's (npipes is 0 in the snapshot).
      for (int v = 0; v < job_shell->nvars; ++v)
        heap_free(job_shell->vars[v]);
      heap_free(job_shell->vars);
      heap_free(job_shell);
      job.job_shell = nullptr;
    }
  }
  if (saved_cwd != nullptr) {
    chdir_path(saved_cwd);
    heap_free(saved_cwd);
  }
  shell_free(&sh);
  return (status & 0xff) << 8;
}

int shell_execute(const char *command, int popen_fd, int popen_mode) {
  int in_fd = (popen_mode == 2 || popen_mode == 3) ? popen_fd : -1;
  int out_fd = (popen_mode == 1 || popen_mode == 3) ? popen_fd : -1;
  return shell_execute2(command, in_fd, out_fd, nullptr, nullptr, 0);
}

// Command substitution capture through a temp file (no pipe
// deadlock however much the command writes).  Trailing newlines
// are stripped, per POSIX.
char *shell_capture(Shell *sh, const char *command) {
  char path[640] = {};
  int fd = shell_temp_fd(path, sizeof(path));
  if (fd < 0)
    return nullptr;
  int wait_status = shell_execute2(command, -1, fd, sh, nullptr, 0);
  sh->last_status = (wait_status >> 8) & 0xff;
  fd_seek(fd, 0, 0);
  ShellBuf buf;
  char chunk[4096];
  for (;;) {
    auto got = fd_read(fd, chunk, sizeof(chunk));
    if (got.error != 0 || got.value == 0)
      break;
    buf.put(chunk, got.value);
  }
  fd_close(fd);
  if (path[0] != '\0')
    shell_temp_unlink(path);
  while (buf.len > 0 && buf.data[buf.len - 1] == '\n')
    buf.data[--buf.len] = '\0';
  return buf.finish();
}

} // namespace

int system_impl(const char *command, int *status) {
  if (command == nullptr) {
    *status = 1; // a shell (this one) is available
    return 0;
  }
  *status = shell_execute(command, -1, 0);
  return 0;
}

// popen runs the shell on a thread: the command may be a
// sequence of pipelines whose output the caller drains through
// the stream, so executing it synchronously inside popen()
// would deadlock on a full pipe.  pclose joins the thread.
struct PopenRun {
  char *command = nullptr;
  int child_fd = -1; // socketpair end handed to the shell
  int mode = 1; // 1=reading 2=writing 3=both
  int status = 0;
  HANDLE thread = nullptr;
  // File-backed fallback (socket layer not linked): the stream
  // is a temp file.  Reading runs the shell to completion inside
  // popen and rewinds; writing defers the shell to pclose.  The
  // data and the exit status are exact; only the timing differs
  // from a pipe (no incremental delivery, and a command that
  // never terminates blocks popen/pclose instead of the first
  // read/write).  temp_fd is a dup of the stream fd so pclose
  // can still reach the file after the stream fd is closed.
  bool file_backed = false;
  char *temp_path = nullptr;
  int temp_fd = -1;
};

DWORD popen_thread(void *param) {
  auto *run = static_cast<PopenRun *>(param);
  run->status = shell_execute(run->command, run->child_fd, run->mode);
  fd_close(run->child_fd);
  return 0;
}

int popen_impl(const char *command, const char *type, int *fd_out,
               void **run_out) {
  if (command == nullptr || type == nullptr)
    return EINVAL;
  bool reading;
  bool both = false;
  if (type[0] == 'r')
    reading = true;
  else if (type[0] == 'w')
    reading = false;
  else
    return EINVAL;
  for (int i = 1; type[i] != '\0'; ++i) {
    if (type[i] == '+')
      both = true;
    else if (type[i] != 'e' && type[i] != 'b')
      return EINVAL;
  }
  int pair[2];
  if (sock_socketpair == nullptr ||
      sock_socketpair(AF_UNIX_V, SOCK_STREAM_V, 0, pair) != 0) {
    // No socket layer in this program (popen must not drag ws2
    // into every binary that links the ext layer): fall back to
    // a temp file.  "r+"/"w+" need a bidirectional channel and
    // keep failing honestly in this configuration.
    if (both)
      return EIO;
    char dir[512];
    if (temp_dir_path(dir, sizeof(dir)) == nullptr)
      return EIO;
    static int popen_counter = 0;
    char path[640];
    int fd = -1;
    for (int attempt = 0; attempt < 64 && fd < 0; ++attempt) {
      int n = ++popen_counter;
      // dir + "/.wince-popen-<tick>-<n>.tmp" without printf.
      size_t len = str_len(dir);
      inline_memcpy(path, dir, len);
      const char *mid = "/.wince-popen-";
      inline_memcpy(path + len, mid, str_len(mid));
      len += str_len(mid);
      unsigned tick = ::GetTickCount();
      char digits[24];
      int dlen = 0;
      unsigned values[2] = {tick, static_cast<unsigned>(n)};
      for (int part = 0; part < 2; ++part) {
        if (part != 0)
          digits[dlen++] = '-';
        char rev[12];
        int rlen = 0;
        unsigned v = values[part];
        do {
          rev[rlen++] = static_cast<char>('0' + v % 10);
          v /= 10;
        } while (v != 0);
        while (rlen > 0)
          digits[dlen++] = rev[--rlen];
      }
      inline_memcpy(path + len, digits, static_cast<size_t>(dlen));
      len += static_cast<size_t>(dlen);
      const char *suffix = ".tmp";
      inline_memcpy(path + len, suffix, str_len(suffix) + 1);
      auto opened = fd_open_flags(AT_FDCWD_VALUE, path,
                                  O_RDWR_V | O_CREAT_V | O_EXCL_V);
      if (opened.has_value())
        fd = opened.value();
    }
    if (fd < 0)
      return EIO;
    auto *run = static_cast<PopenRun *>(heap_alloc(sizeof(PopenRun)));
    if (run == nullptr) {
      fd_close(fd);
      char *resolved = nullptr;
      int error = 0;
      resolved = resolve_path(path, &error);
      if (resolved != nullptr) {
        unlink_resolved(resolved);
        heap_free(resolved);
      }
      return ENOMEM;
    }
    *run = PopenRun{};
    run->command = str_dup(command);
    run->mode = reading ? 1 : 2;
    run->file_backed = true;
    run->temp_path = str_dup(path);
    auto dup = fd_dup(fd, 0, -1);
    run->temp_fd = dup.has_value() ? dup.value() : -1;
    if (reading) {
      run->status = shell_execute(run->command, fd, 1);
      fd_seek(fd, 0, 0);
    }
    *fd_out = fd;
    *run_out = run;
    return 0;
  }
  auto *run = static_cast<PopenRun *>(heap_alloc(sizeof(PopenRun)));
  if (run == nullptr) {
    fd_close(pair[0]);
    fd_close(pair[1]);
    return ENOMEM;
  }
  *run = PopenRun{};
  run->command = str_dup(command);
  run->child_fd = pair[1];
  // "r+"/"w+" attach the same socketpair end to the first
  // stage's stdin and the last stage's stdout.
  run->mode = both ? 3 : (reading ? 1 : 2);
  DWORD tid = 0;
  run->thread = ::CreateThread(nullptr, 256 * 1024, &popen_thread, run, 0,
                               &tid);
  if (run->thread == nullptr) {
    heap_free(run->command);
    heap_free(run);
    fd_close(pair[0]);
    fd_close(pair[1]);
    return EAGAIN;
  }
  *fd_out = pair[0];
  *run_out = run;
  return 0;
}

namespace {
struct PopenStream {
  void *file = nullptr;
  void *run = nullptr;
};
PopenStream popen_streams[32];
} // namespace

void popen_stream_register(void *file, void *run) {
  for (auto &slot : popen_streams)
    if (slot.file == nullptr) {
      slot.file = file;
      slot.run = run;
      return;
    }
}
void *popen_stream_take(void *file) {
  for (auto &slot : popen_streams)
    if (slot.file == file) {
      void *run = slot.run;
      slot.file = nullptr;
      slot.run = nullptr;
      return run;
    }
  return nullptr;
}

int pclose_impl(void *run_ptr, int *status) {
  auto *run = static_cast<PopenRun *>(run_ptr);
  if (run == nullptr)
    return EINVAL;
  if (run->file_backed) {
    if (run->mode == 2 && run->temp_fd >= 0) {
      // Writing: the caller has finished feeding the stream;
      // run the shell now with the temp file as its stdin.
      fd_seek(run->temp_fd, 0, 0);
      run->status = shell_execute(run->command, run->temp_fd, 2);
    }
    if (run->temp_fd >= 0)
      fd_close(run->temp_fd);
    if (run->temp_path != nullptr) {
      int error = 0;
      char *resolved = resolve_path(run->temp_path, &error);
      if (resolved != nullptr) {
        unlink_resolved(resolved);
        heap_free(resolved);
      }
      heap_free(run->temp_path);
    }
    *status = run->status;
    heap_free(run->command);
    heap_free(run);
    return 0;
  }
  ::WaitForSingleObject(run->thread, 0xFFFFFFFFu);
  ::CloseHandle(run->thread);
  *status = run->status;
  heap_free(run->command);
  heap_free(run);
  return 0;
}


int execve_impl(const char *path, char *const *argv, char *const *envp) {
  return partial::execve(path, argv, envp, false);
}
int execvp_impl(const char *file, char *const *argv, char *const *envp) {
  return partial::execve(file, argv, envp, true);
}
int execveat_impl(int dirfd, const char *path, char *const *argv,
                  char *const *envp, int flags) {
  return partial::execveat(dirfd, path, argv, envp, flags);
}
int fexecve_impl(int fd, char *const *argv, char *const *envp) {
  return partial::fexecve(fd, argv, envp);
}
int lockf_impl(int fd, int cmd, int64_t len) {
  return fd_lockf(fd, cmd, len);
}
int waitid_impl(int idtype, int32_t id, int options, int32_t *pid_out,
                int *code_out, int *status_out) {
  // P_ALL=0, P_PID=1, P_PGID=2; WEXITED=4, WSTOPPED=2,
  // WCONTINUED=8, WNOWAIT=0x1000000, WNOHANG=1.
  if (!(options & (4 | 2 | 8)) && !(options & 1))
    return EINVAL;
  int32_t wanted = idtype == 0 ? -1 : idtype == 1 ? id : -id;
  if (idtype == 2 && id == 0)
    wanted = 0;
  int status = 0;
  int error = 0;
  int wait_options = options & (1 | 2 | 8); // WNOHANG|WUNTRACED|WCONTINUED
  if (!(options & 4))
    wait_options |= 1; // stop/continue only: do not block on exit
  int32_t pid = proc_waitpid(wanted, &status, wait_options, &error);
  if (pid < 0)
    return error;
  *pid_out = pid;
  if (pid == 0) {
    *code_out = 0;
    *status_out = 0;
    return 0;
  }
  if (status == 0xffff) {
    *code_out = 6; // CLD_CONTINUED
    *status_out = 18; // SIGCONT
  } else if ((status & 0xff) == 0x7f) {
    *code_out = 5; // CLD_STOPPED
    *status_out = (status >> 8) & 0xff;
  } else if ((status & 0x7f) == 0) {
    *code_out = 1; // CLD_EXITED
    *status_out = (status >> 8) & 0xff;
  } else {
    *code_out = 2;
    *status_out = status & 0x7f;
  }
  return 0;
}
int daemon_impl(int nochdir, int noclose) {
  return partial::daemon(nochdir, noclose);
}

// --- filesystem extras ------------------------------------------------------

int chroot_impl(const char *path) {
  if (path == nullptr)
    return EFAULT;
  if (complete::identity_euid() != 0)
    return EPERM; // privileged in the virtual identity model
  StatResult st;
  int rc = stat_at(AT_FDCWD_VALUE, path, &st);
  if (rc != 0)
    return rc;
  if ((st.mode & 0170000) != 0040000)
    return ENOTDIR;
  return chroot_path(path);
}

int symlinkat_impl(const char *target, int dirfd, const char *path) {
  if (target == nullptr || path == nullptr)
    return EFAULT;
  int error = 0;
  char *resolved = resolve_at(dirfd, path, &error);
  if (resolved == nullptr)
    return error;
  int rc = symlink_create_resolved(target, resolved);
  heap_free(resolved);
  return rc;
}
int symlink_impl(const char *target, const char *path) {
  return symlinkat_impl(target, AT_FDCWD_VALUE, path);
}
int linkat_impl(int olddirfd, const char *oldpath, int newdirfd,
                const char *newpath, int flags) {
  // AT_SYMLINK_FOLLOW is the only defined flag.
  if ((flags & ~0x400) != 0)
    return EINVAL;
  if (oldpath == nullptr || newpath == nullptr)
    return EFAULT;
  if (oldpath[0] == '\0' || newpath[0] == '\0')
    return ENOENT;
  StatResult st;
  int rc = stat_at(olddirfd, oldpath, &st);
  if (rc != 0)
    return rc;
  if ((st.mode & 0170000) == 0040000)
    return EPERM; // no directory hard links
  int error = 0;
  char *old_resolved = resolve_at(olddirfd, oldpath, &error);
  if (old_resolved == nullptr)
    return error;
  // With AT_SYMLINK_FOLLOW, link to the symlink's target;
  // without it, link to the symlink marker itself (opening the
  // hard link then follows the symlink, as on Linux).
  if ((flags & 0x400) != 0) {
    for (int depth = 0; depth < 8; ++depth) {
      char target[1024];
      if (link_read_resolved(old_resolved, target, sizeof(target)) != 3)
        break;
      char *next = link_target_resolved(old_resolved, target, &error);
      if (next == nullptr) {
        heap_free(old_resolved);
        return error;
      }
      heap_free(old_resolved);
      old_resolved = next;
    }
  }
  char *resolved = resolve_at(newdirfd, newpath, &error);
  if (resolved == nullptr) {
    heap_free(old_resolved);
    return error;
  }
  // The marker stores the resolved absolute target.  Storing
  // oldpath as given resolved it against the new link's
  // directory, so link("a.txt", "sub/hard") pointed at
  // sub/a.txt.  Resolution follows the marker like a symlink
  // but lstat reports the target (hard-link observable shape).
  // Marker backend (Emulated): the sidecar link index
  // (partial_link.cpp) maintains nlink and keeps hard links
  // alive across unlink/rename of the original name; foreign
  // processes see the marker/sidecar files.
  rc = hardlink_create_resolved(old_resolved, resolved);
  heap_free(old_resolved);
  heap_free(resolved);
  return rc;
}
int link_impl(const char *oldpath, const char *newpath) {
  return linkat_impl(AT_FDCWD_VALUE, oldpath, AT_FDCWD_VALUE, newpath, 0);
}

int mkfifo_at_impl(int dirfd, const char *path, uint32_t mode) {
  (void)mode;
  if (path == nullptr)
    return EFAULT;
  int error = 0;
  char *resolved = resolve_at(dirfd, path, &error);
  if (resolved == nullptr)
    return error;
  int rc = fifo_create_resolved(resolved);
  heap_free(resolved);
  return rc;
}

int mknod_at_impl(int dirfd, const char *path, uint32_t mode, uint64_t dev) {
  (void)dev;
  uint32_t type = mode & 0170000;
  if (type == 0010000) // S_IFIFO
    return mkfifo_at_impl(dirfd, path, mode);
  if (type == 0100000) { // S_IFREG: create an empty file
    auto fd = fd_open_flags(dirfd, path, O_WRONLY_V | O_CREAT_V | O_EXCL_V);
    if (!fd.has_value())
      return fd.error();
    fd_close(fd.value());
    return 0;
  }
  return EPERM; // device nodes cannot be created
}

int statx_impl(int dirfd, const char *path, int flags, unsigned mask,
               StatxResult *out) {
  (void)mask;
  if (out == nullptr)
    return EFAULT;
  StatResult st;
  int rc;
  if ((flags & 0x1000) && (path == nullptr || path[0] == '\0')) {
    rc = stat_fd(dirfd, &st); // AT_EMPTY_PATH
  } else {
    if (path == nullptr)
      return EFAULT;
    rc = stat_at(dirfd, path, &st);
  }
  if (rc != 0)
    return rc;
  *out = StatxResult{};
  // STATX_BASIC_STATS | STATX_BTIME when the FS recorded it.
  out->mask = 0x7ff | (st.has_btime ? 0x800 : 0);
  out->blksize = 4096;
  out->nlink = st.nlink;
  out->uid = static_cast<uint32_t>(complete::identity_euid());
  out->gid = static_cast<uint32_t>(complete::identity_egid());
  out->mode = static_cast<uint16_t>(st.mode);
  out->ino = st.ino;
  out->size = static_cast<uint64_t>(st.size);
  out->blocks = static_cast<uint64_t>((st.size + 511) / 512);
  out->atime_sec = st.atime_sec;
  out->atime_nsec = st.atime_nsec;
  out->btime_sec = st.btime_sec;
  out->btime_nsec = st.btime_nsec;
  out->ctime_sec = st.ctime_sec;
  out->ctime_nsec = st.ctime_nsec;
  out->mtime_sec = st.mtime_sec;
  out->mtime_nsec = st.mtime_nsec;
  out->dev_major = 0;
  out->dev_minor = static_cast<uint32_t>(st.dev);
  return 0;
}

namespace {
int copy_between(int in_fd, int64_t *in_off, int out_fd, int64_t *out_off,
                 size_t len, size_t *done, bool peek) {
  char buf[8192];
  size_t total = 0;
  int64_t saved_in = -1;
  if (peek && in_off == nullptr) {
    auto cur = fd_seek(in_fd, 0, 1 /* SEEK_CUR */);
    if (cur.has_value())
      saved_in = cur.value();
  }
  while (total < len) {
    size_t want = len - total < sizeof(buf) ? len - total : sizeof(buf);
    IoResult read_result;
    if (in_off != nullptr) {
      read_result = fd_pread(in_fd, buf, want, *in_off);
    } else {
      read_result = fd_read(in_fd, buf, want);
    }
    if (read_result.error != 0) {
      if (total > 0)
        break;
      return read_result.error;
    }
    if (read_result.value == 0)
      break; // EOF
    size_t chunk = read_result.value;
    size_t written = 0;
    while (written < chunk) {
      IoResult write_result;
      if (out_off != nullptr) {
        write_result =
            fd_pwrite(out_fd, buf + written, chunk - written, *out_off);
      } else {
        write_result = fd_write(out_fd, buf + written, chunk - written);
      }
      if (write_result.error != 0) {
        if (total + written > 0) {
          total += written;
          *done = total;
          return 0;
        }
        return write_result.error;
      }
      written += write_result.value;
      if (out_off != nullptr)
        *out_off += static_cast<int64_t>(write_result.value);
    }
    if (in_off != nullptr)
      *in_off += static_cast<int64_t>(chunk);
    total += chunk;
  }
  if (peek && saved_in >= 0)
    fd_seek(in_fd, saved_in, 0 /* SEEK_SET */);
  *done = total;
  return 0;
}
} // namespace

int copy_file_range_impl(int in_fd, int64_t *in_off, int out_fd,
                         int64_t *out_off, size_t len, unsigned flags,
                         size_t *done) {
  if (flags != 0)
    return EINVAL;
  return copy_between(in_fd, in_off, out_fd, out_off, len, done, false);
}
int sendfile_impl(int out_fd, int in_fd, int64_t *offset, size_t count,
                  size_t *done) {
  return copy_between(in_fd, offset, out_fd, nullptr, count, done, false);
}
int splice_impl(int fd_in, int64_t *off_in, int fd_out, int64_t *off_out,
                size_t len, unsigned flags, size_t *done) {
  (void)flags;
  return copy_between(fd_in, off_in, fd_out, off_out, len, done, false);
}
int tee_impl(int fd_in, int fd_out, size_t len, unsigned flags, size_t *done) {
  (void)flags;
  // tee does not consume: only seekable inputs can be restored.
  return copy_between(fd_in, nullptr, fd_out, nullptr, len, done, true);
}

int fallocate_impl(int fd, int mode, int64_t offset, int64_t len) {
  return partial::fallocate(fd, mode, offset, len);
}
int syncfs_impl(int fd) {
  return fsync_fd(fd);
}
void sync_impl() {
  // No global flush primitive; per-fd fsync is the caller's tool.
}
int posix_fadvise_impl(int fd, int64_t offset, int64_t len, int advice) {
  return partial::posix_fadvise(fd, offset, len, advice);
}
int posix_fallocate_impl(int fd, int64_t offset, int64_t len) {
  return partial::posix_fallocate(fd, offset, len);
}

int mincore_impl(void *addr, size_t length, unsigned char *vec) {
  return partial::mincore(addr, length, vec);
}
int mlock_impl(const void *addr, size_t len) {
  return partial::mlock(addr, len, 0);
}
int mlock2_impl(const void *addr, size_t len, unsigned flags) {
  return partial::mlock(addr, len, flags);
}
int munlock_impl(const void *addr, size_t len) {
  return partial::munlock(addr, len);
}
int mlockall_impl(int flags) { return partial::mlockall(flags); }
int munlockall_impl() { return partial::munlockall(); }

int shm_open_impl(const char *name, int oflag, uint32_t mode) {
  (void)mode;
  if (name == nullptr || name[0] != '/' || name[1] == '\0')
    return -EINVAL;
  for (const char *p = name + 1; *p != '\0'; ++p)
    if (*p == '/')
      return -EINVAL;
  char dir[512];
  if (temp_dir_path(dir, sizeof(dir)) == nullptr)
    return -ENOMEM;
  char path[640];
  size_t pos = 0;
  for (const char *p = dir; *p != '\0' && pos + 1 < sizeof(path); ++p)
    path[pos++] = *p;
  const char *prefix = "/.wince-shm-";
  for (const char *p = prefix; *p != '\0' && pos + 1 < sizeof(path); ++p)
    path[pos++] = *p;
  for (const char *p = name + 1; *p != '\0' && pos + 1 < sizeof(path); ++p)
    path[pos++] = *p;
  path[pos] = '\0';
  auto fd = fd_open_flags(AT_FDCWD_VALUE, path, oflag);
  return fd.has_value() ? fd.value() : -fd.error();
}

int shm_unlink_impl(const char *name) {
  if (name == nullptr || name[0] != '/')
    return EINVAL;
  char dir[512];
  if (temp_dir_path(dir, sizeof(dir)) == nullptr)
    return ENOMEM;
  char path[640];
  size_t pos = 0;
  for (const char *p = dir; *p != '\0' && pos + 1 < sizeof(path); ++p)
    path[pos++] = *p;
  const char *prefix = "/.wince-shm-";
  for (const char *p = prefix; *p != '\0' && pos + 1 < sizeof(path); ++p)
    path[pos++] = *p;
  for (const char *p = name + 1; *p != '\0' && pos + 1 < sizeof(path); ++p)
    path[pos++] = *p;
  path[pos] = '\0';
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return error;
  int rc = unlink_resolved(resolved);
  heap_free(resolved);
  return rc;
}

int memfd_create_impl(const char *name, unsigned flags) {
  (void)name;
  if (flags & ~(1u | 2u)) // MFD_CLOEXEC=1, MFD_ALLOW_SEALING=2
    return -EINVAL;
  char dir[512];
  if (temp_dir_path(dir, sizeof(dir)) == nullptr)
    return -ENOMEM;
  for (int attempt = 0; attempt < 64; ++attempt) {
    unsigned int r = 0;
    ::rand_s(&r);
    char path[640];
    size_t pos = 0;
    for (const char *p = dir; *p != '\0' && pos + 1 < sizeof(path); ++p)
      path[pos++] = *p;
    const char *prefix = "/.wince-memfd-";
    for (const char *p = prefix; *p != '\0' && pos + 1 < sizeof(path); ++p)
      path[pos++] = *p;
    char digits[12];
    int nd = 0;
    unsigned int v = r;
    do {
      digits[nd++] = static_cast<char>('0' + v % 10);
      v /= 10;
    } while (v != 0);
    while (nd > 0 && pos + 1 < sizeof(path))
      path[pos++] = digits[--nd];
    path[pos] = '\0';
    auto fd = fd_open_flags(AT_FDCWD_VALUE, path,
                            O_RDWR_V | O_CREAT_V | O_EXCL_V |
                                ((flags & 1) ? O_CLOEXEC_V : 0));
    if (!fd.has_value())
      continue;
    int error = 0;
    char *resolved = resolve_path(path, &error);
    if (resolved != nullptr) {
      unlink_resolved(resolved); // anonymous from here on
      heap_free(resolved);
    }
    return fd.value();
  }
  return -ENOSPC;
}

int clearenv_impl() {
  auto &manager = internal::EnvironmentManager::get_instance();
  // Collect names first; unset mutates the array.
  char *names[256];
  int count = 0;
  for (char **it = manager.begin(); it != manager.end() && count < 256;
       ++it) {
    const char *entry = *it;
    size_t n = 0;
    while (entry[n] != '\0' && entry[n] != '=')
      ++n;
    auto *name = static_cast<char *>(heap_alloc(n + 1));
    if (name == nullptr)
      break;
    inline_memcpy(name, entry, n);
    name[n] = '\0';
    names[count++] = name;
  }
  for (int i = 0; i < count; ++i) {
    manager.unset(cpp::string_view(names[i], str_len(names[i])));
    heap_free(names[i]);
  }
  return 0;
}

int scandir_impl(const char *path, int (*filter)(const void *),
                 int (*compar)(const void *, const void *), void ***list_out,
                 int *count_out) {
  if (path == nullptr || list_out == nullptr)
    return EFAULT;
  auto dir = dir_open(path);
  if (!dir.has_value())
    return dir.error();
  // Public struct dirent layout as generated for WinCE:
  // ino_t(4) d_type(1) d_name[256], matching readdir's copy.
  constexpr size_t DIRENT_SIZE = 264;
  void **list = nullptr;
  int count = 0, cap = 0;
  const DirEntry *entry;
  while ((entry = dir_read(dir.value())) != nullptr) {
    auto *record = static_cast<unsigned char *>(heap_alloc(DIRENT_SIZE));
    if (record == nullptr) {
      dir_close(dir.value());
      for (int i = 0; i < count; ++i)
        heap_free(list[i]);
      heap_free(list);
      return ENOMEM;
    }
    for (size_t i = 0; i < DIRENT_SIZE; ++i)
      record[i] = 0;
    uint32_t ino = static_cast<uint32_t>(entry->ino);
    inline_memcpy(record, &ino, 4);
    record[4] = entry->type;
    str_copy(reinterpret_cast<char *>(record + 5), entry->name, 256);
    if (filter != nullptr && filter(record) == 0) {
      heap_free(record);
      continue;
    }
    if (count == cap) {
      cap = cap != 0 ? cap * 2 : 16;
      auto **fresh =
          static_cast<void **>(heap_realloc(list, sizeof(void *) * cap));
      if (fresh == nullptr) {
        heap_free(record);
        dir_close(dir.value());
        for (int i = 0; i < count; ++i)
          heap_free(list[i]);
        heap_free(list);
        return ENOMEM;
      }
      list = fresh;
    }
    list[count++] = record;
  }
  dir_close(dir.value());
  if (compar != nullptr) {
    // Insertion sort: directory sizes here are small.
    for (int i = 1; i < count; ++i) {
      void *key = list[i];
      int j = i - 1;
      while (j >= 0 && compar(&list[j], &key) > 0) {
        list[j + 1] = list[j];
        --j;
      }
      list[j + 1] = key;
    }
  }
  *list_out = list;
  *count_out = count;
  return 0;
}

int readlinkat_impl(int dirfd, const char *path, char *buf, size_t len,
                    size_t *done) {
  return partial::readlinkat(dirfd, path, buf, len, done);
}

int fchownat_impl(int dirfd, const char *path, int32_t uid, int32_t gid,
                  int flags) {
  (void)flags;
  if (path == nullptr)
    return EFAULT;
  // No per-file owner storage: chown to the current effective
  // ids (what statx reports) is a no-op success, anything else
  // would claim a change that cannot be represented.
  if ((uid != -1 && uid != complete::identity_euid()) ||
      (gid != -1 && gid != complete::identity_egid()))
    return EPERM;
  StatResult st;
  return stat_at_flags(dirfd, path, &st, (flags & 0x100) == 0);
}
int chown_impl(const char *path, int32_t uid, int32_t gid) {
  return fchownat_impl(AT_FDCWD_VALUE, path, uid, gid, 0);
}
int lchown_impl(const char *path, int32_t uid, int32_t gid) {
  return fchownat_impl(AT_FDCWD_VALUE, path, uid, gid, 0x100);
}
int fchown_impl(int fd, int32_t uid, int32_t gid) {
  if ((uid != -1 && uid != complete::identity_euid()) ||
      (gid != -1 && gid != complete::identity_egid()))
    return EPERM;
  StatResult st;
  return stat_fd(fd, &st);
}
int faccessat2_impl(int dirfd, const char *path, int mode, int flags) {
  (void)flags;
  return access_at(dirfd, path, mode);
}

// --- memory -----------------------------------------------------------------

void *memalign_impl(size_t alignment, size_t size) {
  if (alignment == 0 || (alignment & (alignment - 1)) != 0)
    return nullptr;
  return heap_alloc_aligned(alignment, size != 0 ? size : 1);
}

void *valloc_impl(size_t size) { return memalign_impl(4096, size); }
void *pvalloc_impl(size_t size) {
  size_t rounded = (size + 4095) & ~static_cast<size_t>(4095);
  return memalign_impl(4096, rounded != 0 ? rounded : 4096);
}
int posix_memalign_impl(void **out, size_t alignment, size_t size) {
  if (out == nullptr)
    return EINVAL;
  if (alignment < sizeof(void *) || (alignment & (alignment - 1)) != 0)
    return EINVAL;
  void *p = memalign_impl(alignment, size);
  if (p == nullptr)
    return ENOMEM;
  *out = p;
  return 0;
}

void arc4random_buf_impl(void *buf, size_t len) {
  auto *p = static_cast<unsigned char *>(buf);
  while (len > 0) {
    unsigned int r = 0;
    if (::rand_s(&r) != 0) {
      // No fallback entropy source; fill with a tick-derived
      // pattern rather than leaving the buffer untouched.
      r = ::GetTickCount() * 2654435761u;
    }
    size_t chunk = len < sizeof(r) ? len : sizeof(r);
    inline_memcpy(p, &r, chunk);
    p += chunk;
    len -= chunk;
  }
}
uint32_t arc4random_impl() {
  uint32_t value = 0;
  arc4random_buf_impl(&value, sizeof(value));
  return value;
}
uint32_t arc4random_uniform_impl(uint32_t upper) {
  if (upper == 0)
    return 0;
  uint32_t limit = (~0u / upper) * upper;
  for (;;) {
    uint32_t value = arc4random_impl();
    if (value < limit)
      return value % upper;
  }
}

// --- network extras -----------------------------------------------------------

int getifaddrs_impl(IfAddr **out, int *count) {
  return partial::getifaddrs(out, count);
}
void freeifaddrs_impl(IfAddr *list) { heap_free(list); }
unsigned if_nametoindex_impl(const char *name) {
  return partial::if_nametoindex(name);
}
char *if_indextoname_impl(unsigned index, char *buf) {
  return partial::if_indextoname(index, buf);
}
int if_nameindex_impl(IfNameIndex **out, int *count) {
  partial::IfNameIndex *list = nullptr;
  int rc = partial::if_nameindex(&list, count);
  *out = reinterpret_cast<IfNameIndex *>(list);
  return rc;
}
void if_freenameindex_impl(IfNameIndex *list) {
  partial::if_freenameindex(
      reinterpret_cast<partial::IfNameIndex *>(list));
}

} // namespace ext
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

// SA_ONSTACK support for signal_state.cpp: returns the alternate
// stack top to switch to, or nullptr.  Marks this thread as on
// the alternate stack until __wince_altstack_leave.
extern "C" void *__wince_altstack_top() {
  using namespace LIBC_NAMESPACE::wince::ext;
  if (alt_stack.sp == nullptr || (alt_stack.flags & 2) != 0 ||
      on_alt_stack)
    return nullptr;
  on_alt_stack = true;
  uintptr_t top = reinterpret_cast<uintptr_t>(alt_stack.sp) +
                  alt_stack.size;
  return reinterpret_cast<void *>(top & ~uintptr_t(7));
}
extern "C" void __wince_altstack_leave() {
  LIBC_NAMESPACE::wince::ext::on_alt_stack = false;
}

// Weak hook for __wince_fd_is_terminal (complete.cpp): pty ends
// are terminals, and isatty / fd_is_terminal must agree.
extern "C" int __wince_ext_is_pty_fd(int fd) {
  using namespace LIBC_NAMESPACE::wince;
  return ext::isatty_impl(fd) == 1 ? 1 : 0;
}

// Weak-hook definition for the socket layer's gethostname: the
// ext fallback hostname, or nullptr when sethostname went to the
// posix2 UTS state (or was never called).  Weakly referenced, so
// socket-only programs do not pull ext in.
extern "C" const char *__wince_ext_hostname(void) {
  using namespace LIBC_NAMESPACE::wince::ext;
  return ext_hostname_set ? ext_hostname : nullptr;
}
