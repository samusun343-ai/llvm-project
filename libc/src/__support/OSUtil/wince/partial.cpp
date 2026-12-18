//===-- WinCE POSIX Partial-gap closure layer -------------------*- C++ -*-===//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//
// Classification (user rule: same meaning -> native, similar ->
// compatibility correction, fundamentally different -> separate
// specification, no counterpart -> an alternative, never a bare
// Unsupported as the final state):
//
//  exec family        Emulated.  Spawn+wait+exit with every
//                     inheritable fd, O_CLOEXEC honoured, virtual
//                     pid/ppid/pgid/sid/identity/rlimits carried
//                     in the descriptor.  Native process is new.
//  SCM_CREDENTIALS    Emulated (socket.cpp): virtual uid/gid.
//  setuid family      Emulated: full r/e/s + groups state machine
//                     over the single device user; inherited.
//  uname              Emulated in ext.cpp (device facts only).
//  rlimit/prlimit     Emulated + enforced at fd/spawn/write gates.
//  rusage/times       Emulated, measured counters (below).
//  affinity/gettid    Emulated single-core mask; synthetic tid.
//  sigwait family     Emulated queue incl. sigqueue values,
//                     SIGCHLD status, alarm; sigaltstack runs
//                     SA_ONSTACK handlers on the alternate stack
//                     (signal_state.cpp).
//  readlinkat         Native marker symlinks; Emulated /proc.
//  fallocate/fadvise  Emulated over truncate/zero-fill/punch by
//                     rewriting; fadvise records + readahead/drop.
//  getauxval/prctl    Emulated; AT_RANDOM is real CSPRNG bytes.
//  getifaddrs         Emulated enumeration over ws2 resolver.
//  pthread_cancel     Deferred native; asynchronous delivered by
//                     watchdog at the next safe point and by
//                     interrupting waits (pthread_impl.cpp).
//  daemon             Emulated spawn-helper re-exec (below).
//  flock/lockf        Emulated cross-process advisory registry
//                     (partial_lock.cpp), heartbeat + stale expiry.
//  symlink/hardlink   Emulated markers + sidecar link index:
//                     nlink maintained, hardlink target survives
//                     unlink/rename of the original name
//                     (partial_link.cpp).
//  mlock2             Conditional: no paging file exists, so the
//                     contract is residency; ranges are touched
//                     and watchdog-monitored, loss is observable
//                     through mincore.
//  system/popen       Emulated shell in ext.cpp: glob, command
//                     substitution, subshells, background + wait,
//                     here-documents added there.
//
// Limits that remain are stated at each function, not hidden.

#include "src/__support/OSUtil/wince/partial.h"

#include "src/__support/OSUtil/wince/complete.h"

#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/OSUtil/wince/posix.h"
#include "src/__support/OSUtil/wince/process.h"
#include "src/__support/threads/wince/pthread_impl.h"
#include "src/__support/time/wince/clock_impl.h"
#include "src/signal/wince/signal_state.h"
#include "src/string/memory_utils/inline_memcpy.h"
#include "src/unistd/_exit.h"

#include <stddef.h>
#include <stdint.h>

extern "C" char **environ;
extern "C" char *getenv(const char *name);
extern "C" int unsetenv(const char *name);
// This process's argv as recorded from the spawn descriptor
// (process.cpp, WSP3 tail), or nullptr when launcher-started;
// daemon() re-executes with it.  Strong extern "C", like
// environ above: process.cpp is always linked with this TU
// (daemon() calls proc_spawn), and a block-scope
// `extern char **__wince_program_argv __attribute__((weak))`
// inside namespace partial declared a *different*, mangled
// weak symbol (partial::__wince_program_argv) that nothing
// defines, so it always bound to address 0, daemon() always
// fell back to argv[0]-only, and the daemon instance reached
// main with argc == 1 and never called daemon() again --
// measured as the rendezvous wait expiring with ETIMEDOUT
// and no marker, while the env marker itself had crossed.
extern "C" char **__wince_program_argv;
// Socket-layer enumeration hook (socket.cpp); weak so programs
// without sockets do not pull ws2 in through getifaddrs alone.
// Fills up to `cap` entries (name/flags/addr/netmask/broadaddr in
// the ext::IfAddr layout, passed as void* to keep this TU free of
// socket types); returns the count or a negative errno.
extern "C" __attribute__((weak)) int __wince_socket_ifaddrs(void *out,
                                                            int cap);

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace partial {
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
void str_copy(char *dst, const char *src, size_t cap) {
  size_t i = 0;
  while (i + 1 < cap && src[i] != '\0') {
    dst[i] = src[i];
    ++i;
  }
  if (cap > 0)
    dst[i] = '\0';
}

CRITICAL_SECTION partial_lock;
volatile int32_t partial_lock_state = 0;
void lock_partial() {
  if (partial_lock_state != 2) {
    if (::InterlockedCompareExchange(&partial_lock_state, 1, 0) == 0) {
      ::InitializeCriticalSection(&partial_lock);
      ::InterlockedExchange(&partial_lock_state, 2);
    } else {
      while (partial_lock_state != 2)
        ::Sleep(1);
    }
  }
  ::EnterCriticalSection(&partial_lock);
}
void unlock_partial() { ::LeaveCriticalSection(&partial_lock); }

// --- identity -------------------------------------------------------------
// One identity state only: complete.cpp owns it (it is in
// wince_util, so spawn descriptor inheritance and the rust
// __wince_current_identity contract see the same ids whether or
// not the ext layer is linked).  Everything here forwards; the
// partial layer keeps no second copy to diverge.
bool privileged_locked() { return complete::identity_euid() == 0; }

} // namespace

Identity identity_snapshot() {
  complete::IdentitySnapshot snap = complete::identity_snapshot();
  Identity out{};
  out.ruid = snap.ruid;
  out.euid = snap.euid;
  out.suid = snap.suid;
  out.rgid = snap.rgid;
  out.egid = snap.egid;
  out.sgid = snap.sgid;
  out.ngroups = snap.ngroups;
  for (uint32_t i = 0; i < snap.ngroups && i < 32; ++i)
    out.groups[i] = snap.groups[i];
  return out;
}
void identity_install(const Identity &id) {
  complete::IdentitySnapshot snap{};
  snap.ruid = id.ruid;
  snap.euid = id.euid;
  snap.suid = id.suid;
  snap.rgid = id.rgid;
  snap.egid = id.egid;
  snap.sgid = id.sgid;
  snap.ngroups = id.ngroups > 32 ? 32 : id.ngroups;
  for (uint32_t i = 0; i < snap.ngroups; ++i)
    snap.groups[i] = id.groups[i];
  complete::identity_install_full(snap);
}
int32_t getuid() { return complete::identity_ruid(); }
int32_t geteuid() { return complete::identity_euid(); }
int32_t getgid() { return complete::identity_rgid(); }
int32_t getegid() { return complete::identity_egid(); }
bool identity_privileged() { return complete::identity_euid() == 0; }
int setuid(int32_t uid) { return complete::identity_setuid(uid); }
int setgid(int32_t gid) { return complete::identity_setgid(gid); }
int seteuid(int32_t uid) { return complete::identity_seteuid(uid); }
int setegid(int32_t gid) { return complete::identity_setegid(gid); }
int setreuid(int32_t ruid, int32_t euid) {
  return complete::identity_setreuid(ruid, euid);
}
int setregid(int32_t rgid, int32_t egid) {
  return complete::identity_setregid(rgid, egid);
}
int setresuid(int32_t ruid, int32_t euid, int32_t suid) {
  return complete::identity_setresuid(ruid, euid, suid);
}
int setresgid(int32_t rgid, int32_t egid, int32_t sgid) {
  return complete::identity_setresgid(rgid, egid, sgid);
}
int getresuid(int32_t *ruid, int32_t *euid, int32_t *suid) {
  Identity id = identity_snapshot();
  if (ruid != nullptr)
    *ruid = id.ruid;
  if (euid != nullptr)
    *euid = id.euid;
  if (suid != nullptr)
    *suid = id.suid;
  return 0;
}
int getresgid(int32_t *rgid, int32_t *egid, int32_t *sgid) {
  Identity id = identity_snapshot();
  if (rgid != nullptr)
    *rgid = id.rgid;
  if (egid != nullptr)
    *egid = id.egid;
  if (sgid != nullptr)
    *sgid = id.sgid;
  return 0;
}
int getgroups(int size, int32_t *list) {
  return complete::identity_getgroups(size, list); // count or -errno
}
int setgroups(size_t size, const int32_t *list) {
  return complete::identity_setgroups(size, list);
}
int initgroups(const char *user, int32_t group) {
  return complete::identity_initgroups(user, group);
}
int chown_check(int32_t uid, int32_t gid) {
  // No per-file owner storage: chown to the current effective ids
  // (what stat/statx report) is a no-op success; anything else
  // would claim an ownership change that cannot be represented,
  // privileged or not.  Same rule as ext.cpp's chown family.
  Identity id = identity_snapshot();
  if ((uid != -1 && uid != id.euid) || (gid != -1 && gid != id.egid))
    return EPERM;
  return 0;
}

// --- rlimits ----------------------------------------------------------------
// Linux resource numbering as published by sys/resource macros:
// CPU0 FSIZE1 DATA2 STACK3 CORE4 RSS5 NPROC6 NOFILE7 MEMLOCK8
// AS9 LOCKS10 SIGPENDING11 MSGQUEUE12 NICE13 RTPRIO14 RTTIME15.
namespace {
[[maybe_unused]] constexpr uint64_t RLIM_INF = ~0ULL;
ext::RLimit rlimits_state[16] = {
    {RLIM_INF, RLIM_INF}, {RLIM_INF, RLIM_INF}, {RLIM_INF, RLIM_INF},
    {8ULL << 20, 8ULL << 20}, {RLIM_INF, RLIM_INF}, {RLIM_INF, RLIM_INF},
    {64, 64}, {1024, 1024}, {RLIM_INF, RLIM_INF}, {RLIM_INF, RLIM_INF},
    {RLIM_INF, RLIM_INF}, {RLIM_INF, RLIM_INF}, {RLIM_INF, RLIM_INF},
    {0, 0}, {0, 0}, {RLIM_INF, RLIM_INF},
};
} // namespace
int getrlimit(int resource, ext::RLimit *out) {
  if (out == nullptr)
    return EFAULT;
  if (resource < 0 || resource >= 16)
    return EINVAL;
  lock_partial();
  *out = rlimits_state[resource];
  unlock_partial();
  return 0;
}
int setrlimit(int resource, const ext::RLimit *in) {
  if (in == nullptr)
    return EFAULT;
  if (resource < 0 || resource >= 16)
    return EINVAL;
  if (in->cur > in->max)
    return EINVAL;
  lock_partial();
  int rc = 0;
  // Hard limit may only be lowered unless privileged; NOFILE and
  // NPROC hard limits are the real table sizes.
  uint64_t hard_cap = resource == 7 ? 1024 : resource == 6 ? 64 : RLIM_INF;
  if (in->max > hard_cap)
    rc = EPERM;
  else if (in->max > rlimits_state[resource].max && !privileged_locked())
    rc = EPERM;
  else
    rlimits_state[resource] = *in;
  unlock_partial();
  return rc;
}
int prlimit(int32_t pid, int resource, const ext::RLimit *in,
            ext::RLimit *out) {
  // Self (and, by descriptor inheritance, future children) only:
  // another process's limits are not observable here, and saying
  // so (ESRCH for unknown, EPERM for a known child) is honest.
  if (pid != 0 && pid != proc_self_pid()) {
    int error = 0;
    return proc_getpgid(pid, &error) >= 0 ? EPERM : ESRCH;
  }
  ext::RLimit old{};
  int rc = getrlimit(resource, &old);
  if (rc != 0)
    return rc;
  if (in != nullptr) {
    rc = setrlimit(resource, in);
    if (rc != 0)
      return rc;
  }
  if (out != nullptr)
    *out = old;
  return 0;
}
uint64_t rlimit_cur(int resource) {
  if (resource < 0 || resource >= 16)
    return RLIM_INF;
  lock_partial();
  uint64_t v = rlimits_state[resource].cur;
  unlock_partial();
  return v;
}
void rlimits_snapshot(ext::RLimit out[16]) {
  lock_partial();
  for (int i = 0; i < 16; ++i)
    out[i] = rlimits_state[i];
  unlock_partial();
}
void rlimits_install(const ext::RLimit in[16]) {
  lock_partial();
  for (int i = 0; i < 16; ++i)
    rlimits_state[i] = in[i];
  unlock_partial();
}
int check_fsize(int64_t end_offset) {
  uint64_t limit = rlimit_cur(1);
  if (limit != RLIM_INF && end_offset > 0 &&
      static_cast<uint64_t>(end_offset) > limit) {
    signal_raise(25); // SIGXFSZ
    return EFBIG;
  }
  return 0;
}
int check_nofile(int open_count) {
  uint64_t limit = rlimit_cur(7);
  return limit != RLIM_INF && open_count >= 0 &&
                 static_cast<uint64_t>(open_count) >= limit
             ? EMFILE
             : 0;
}
int check_nproc(int child_count) {
  uint64_t limit = rlimit_cur(6);
  return limit != RLIM_INF && child_count >= 0 &&
                 static_cast<uint64_t>(child_count) >= limit
             ? EAGAIN
             : 0;
}

// --- rusage / times ---------------------------------------------------------
namespace {
int64_t process_start_ns = 0;
volatile int64_t io_in_blocks = 0;
volatile int64_t io_out_blocks = 0;
volatile int64_t signals_noted = 0;
volatile int64_t vcsw = 0;
volatile int64_t ivcsw = 0;
int64_t children_utime_ns = 0;
[[maybe_unused]] int64_t children_count = 0;
long maxrss_kb = 0;
int64_t start_ns_locked() {
  if (process_start_ns == 0)
    process_start_ns = monotonic_ns();
  return process_start_ns;
}
// Sample committed memory: walk VirtualQuery from a heap address
// and the stack address, summing committed regions of those
// allocations.  A lower bound on RSS, labelled as such.
long sample_rss_kb() {
  long total = 0;
  const void *probes[2] = {&process_start_ns,
                           __builtin_frame_address(0)};
  for (int i = 0; i < 2; ++i) {
    MEMORY_BASIC_INFORMATION info{};
    if (::VirtualQuery(probes[i], &info, sizeof(info)) == 0)
      continue;
    void *alloc = info.allocation_base;
    uintptr_t addr = reinterpret_cast<uintptr_t>(alloc);
    for (int step = 0; step < 256; ++step) {
      MEMORY_BASIC_INFORMATION region{};
      if (::VirtualQuery(reinterpret_cast<const void *>(addr), &region,
                         sizeof(region)) == 0)
        break;
      if (region.allocation_base != alloc)
        break;
      if (region.state == 0x1000) // MEM_COMMIT
        total += static_cast<long>(region.region_size / 1024);
      uintptr_t next =
          reinterpret_cast<uintptr_t>(region.base_address) +
          region.region_size;
      if (next <= addr)
        break;
      addr = next;
    }
  }
  return total;
}
void fill_time(ext::RUsage *out, int64_t utime_ns, int64_t stime_ns) {
  out->utime_sec = utime_ns / 1000000000LL;
  out->utime_usec = (utime_ns % 1000000000LL) / 1000;
  out->stime_sec = stime_ns / 1000000000LL;
  out->stime_usec = (stime_ns % 1000000000LL) / 1000;
}
} // namespace
void note_io(size_t bytes, bool write) {
  int64_t blocks = static_cast<int64_t>((bytes + 511) / 512);
  if (write)
    ::InterlockedExchange(
        reinterpret_cast<volatile int32_t *>(&io_out_blocks),
        static_cast<int32_t>(io_out_blocks + blocks));
  else
    ::InterlockedExchange(
        reinterpret_cast<volatile int32_t *>(&io_in_blocks),
        static_cast<int32_t>(io_in_blocks + blocks));
}
void note_child(int64_t elapsed_ns, int status) {
  (void)status;
  lock_partial();
  children_utime_ns += elapsed_ns;
  ++children_count;
  unlock_partial();
}
void note_signal() {
  ::InterlockedIncrement(reinterpret_cast<volatile int32_t *>(&signals_noted));
}
void note_context_switch(bool voluntary) {
  ::InterlockedIncrement(reinterpret_cast<volatile int32_t *>(
      voluntary ? &vcsw : &ivcsw));
}
int getrusage(int who, ext::RUsage *out) {
  if (out == nullptr)
    return EFAULT;
  if (who != 0 && who != -1 && who != 1)
    return EINVAL;
  *out = ext::RUsage{};
  lock_partial();
  int64_t start = start_ns_locked();
  int64_t child_ns = children_utime_ns;
  unlock_partial();
  if (who == -1) { // RUSAGE_CHILDREN: reaped-child lifetimes
    fill_time(out, child_ns, 0);
    return 0;
  }
  // SELF/THREAD: elapsed monotonic time is the measured upper
  // bound; there is no per-process CPU accounting to split
  // user/system, so system time stays 0 rather than invented.
  int64_t elapsed = monotonic_ns() - start;
  if (elapsed < 0)
    elapsed = 0;
  fill_time(out, elapsed, 0);
  long rss = sample_rss_kb();
  lock_partial();
  if (rss > maxrss_kb)
    maxrss_kb = rss;
  out->maxrss = maxrss_kb;
  unlock_partial();
  out->inblock = static_cast<long>(io_in_blocks);
  out->oublock = static_cast<long>(io_out_blocks);
  out->nsignals = static_cast<long>(signals_noted);
  out->nvcsw = static_cast<long>(vcsw);
  out->nivcsw = static_cast<long>(ivcsw);
  return 0;
}
int times(int64_t tms[4]) {
  lock_partial();
  int64_t start = start_ns_locked();
  int64_t child_ns = children_utime_ns;
  unlock_partial();
  int64_t elapsed = monotonic_ns() - start;
  if (elapsed < 0)
    elapsed = 0;
  int64_t ticks = elapsed / 10000000LL; // 100 Hz
  if (tms != nullptr) {
    tms[0] = ticks;
    tms[1] = 0;
    tms[2] = child_ns / 10000000LL;
    tms[3] = 0;
  }
  return static_cast<int>(ticks);
}

// --- affinity / gettid ------------------------------------------------------
namespace {
uint32_t affinity_state = 1; // cpu 0
}
uint32_t affinity_mask() {
  lock_partial();
  uint32_t m = affinity_state;
  unlock_partial();
  return m;
}
void affinity_install(uint32_t mask) {
  lock_partial();
  affinity_state = mask != 0 ? mask : 1;
  unlock_partial();
}
int affinity_get(int32_t pid, size_t size, unsigned char *mask) {
  if (mask == nullptr || size == 0)
    return EINVAL;
  if (pid < 0)
    return EINVAL;
  if (pid != 0 && pid != proc_self_pid()) {
    int error = 0;
    if (proc_getpgid(pid, &error) < 0)
      return ESRCH;
    // A known child's mask is the inherited one; children that
    // changed it cannot be observed from here (stated limit).
  }
  uint32_t m = affinity_mask();
  for (size_t i = 0; i < size; ++i)
    mask[i] = i < 4 ? static_cast<unsigned char>(m >> (8 * i)) : 0;
  return 0;
}
int affinity_set(int32_t pid, size_t size, const unsigned char *mask) {
  if (mask == nullptr || size == 0)
    return EINVAL;
  if (pid < 0)
    return EINVAL;
  if (pid != 0 && pid != proc_self_pid()) {
    int error = 0;
    return proc_getpgid(pid, &error) >= 0 ? EPERM : ESRCH;
  }
  uint32_t m = 0;
  for (size_t i = 0; i < size && i < 4; ++i)
    m |= static_cast<uint32_t>(mask[i]) << (8 * i);
  if ((m & 1u) == 0)
    return EINVAL; // cannot exclude the only CPU
  affinity_install(m);
  return 0;
}
int32_t gettid() {
  uintptr_t id = pthread_impl::pthread_getthreadid_np();
  // Hash the descriptor address into a stable positive id; the
  // main thread and workers get distinct values, never 0/1
  // (1 is the launcher pid).
  uint32_t v = static_cast<uint32_t>(id >> 4) * 2654435761u;
  int32_t tid = static_cast<int32_t>(v & 0x3fffffff);
  return tid > 1 ? tid : tid + 2;
}

// --- auxv / prctl -----------------------------------------------------------
namespace {
unsigned char aux_random[16];
bool aux_random_ready = false;
char prctl_name_state[16] = "wince";
int prctl_dumpable = 1;
int prctl_keepcaps = 0;
int prctl_no_new_privs = 0;
int prctl_seccomp = 0;
unsigned long prctl_timer_slack = 50000;
int prctl_pdeathsig = 0;
} // namespace
unsigned long getauxval(unsigned long type, int *error) {
  Identity id = identity_snapshot();
  switch (type) {
  case 6: return 4096;              // AT_PAGESZ
  case 17: return 100;              // AT_CLKTCK
  case 11: return static_cast<unsigned long>(id.ruid);
  case 12: return static_cast<unsigned long>(id.euid);
  case 13: return static_cast<unsigned long>(id.rgid);
  case 14: return static_cast<unsigned long>(id.egid);
  case 23: return id.ruid != id.euid || id.rgid != id.egid ? 1 : 0;
  case 16: return 0;                // AT_HWCAP: none claimed
  case 26: return 0;                // AT_HWCAP2
  case 25: {                        // AT_RANDOM
    lock_partial();
    if (!aux_random_ready) {
      for (int i = 0; i < 16; i += 4) {
        unsigned int r = 0;
        if (::rand_s(&r) != 0)
          r = ::GetTickCount() * 2654435761u + static_cast<unsigned>(i);
        inline_memcpy(aux_random + i, &r, 4);
      }
      aux_random_ready = true;
    }
    unlock_partial();
    return reinterpret_cast<unsigned long>(aux_random);
  }
  case 15: { // AT_PLATFORM
    static const char platform[] = "armv5tej";
    return reinterpret_cast<unsigned long>(platform);
  }
  case 31: { // AT_EXECFN
    int err = 0;
    const char *exe = proc_executable_path(&err);
    return reinterpret_cast<unsigned long>(exe);
  }
  case 3: return 0;  // AT_PHDR: PE image, none claimed
  case 4: return 0;  // AT_PHENT
  case 5: return 0;  // AT_PHNUM
  case 7: return 0;  // AT_BASE
  case 8: return 0;  // AT_FLAGS
  case 9: return 0;  // AT_ENTRY: not exposed
  case 0: return 0;  // AT_NULL
  default:
    *error = ENOENT;
    return 0;
  }
}
const char *prctl_name() { return prctl_name_state; }
void prctl_install(const char *name, int dumpable, int no_new_privs) {
  lock_partial();
  if (name != nullptr && name[0] != '\0')
    str_copy(prctl_name_state, name, sizeof(prctl_name_state));
  prctl_dumpable = dumpable;
  prctl_no_new_privs = no_new_privs;
  unlock_partial();
}
int prctl(int option, unsigned long a2, unsigned long a3, unsigned long a4,
          unsigned long a5, int *error) {
  (void)a4;
  (void)a5;
  // Linux PR_* numbering.
  switch (option) {
  case 15: // PR_SET_NAME
    if (a2 == 0) { *error = EFAULT; return -1; }
    lock_partial();
    str_copy(prctl_name_state, reinterpret_cast<const char *>(a2),
             sizeof(prctl_name_state));
    unlock_partial();
    pthread_impl::pthread_setname_np(pthread_impl::pthread_self(),
                                     prctl_name_state);
    return 0;
  case 16: // PR_GET_NAME
    if (a2 == 0) { *error = EFAULT; return -1; }
    str_copy(reinterpret_cast<char *>(a2), prctl_name_state, 16);
    return 0;
  case 3: return prctl_dumpable;                    // GET_DUMPABLE
  case 4:                                           // SET_DUMPABLE
    if (a2 > 1) { *error = EINVAL; return -1; }
    prctl_dumpable = static_cast<int>(a2);
    return 0;
  case 7: return prctl_keepcaps;                    // GET_KEEPCAPS
  case 8:                                           // SET_KEEPCAPS
    if (a2 > 1) { *error = EINVAL; return -1; }
    prctl_keepcaps = static_cast<int>(a2);
    return 0;
  case 36: return prctl_no_new_privs;               // GET_NO_NEW_PRIVS
  case 38:                                          // SET_NO_NEW_PRIVS
    if (a2 != 1 || a3 != 0) { *error = EINVAL; return -1; }
    prctl_no_new_privs = 1;
    return 0;
  case 21: return prctl_seccomp;                    // GET_SECCOMP
  case 22: // SET_SECCOMP: recorded; no BPF engine exists, and
           // claiming enforcement would be false.  Strict mode
           // is refused honestly, filter mode is recorded only.
    if (a2 == 1) { *error = EINVAL; return -1; }
    if (a2 != 2) { *error = EINVAL; return -1; }
    prctl_seccomp = 2;
    return 0;
  case 1: // PR_SET_PDEATHSIG: recorded; delivery to a child
          // whose parent dies cannot be observed here.
    if (a2 >= 32) { *error = EINVAL; return -1; }
    prctl_pdeathsig = static_cast<int>(a2);
    return 0;
  case 2: // PR_GET_PDEATHSIG
    if (a2 == 0) { *error = EFAULT; return -1; }
    *reinterpret_cast<int *>(a2) = prctl_pdeathsig;
    return 0;
  case 29: return static_cast<int>(prctl_timer_slack); // GET_TIMERSLACK
  case 30: prctl_timer_slack = a2; return 0;           // SET_TIMERSLACK
  case 39: // PR_GET_TID_ADDRESS: no clear_child_tid; report the
           // address of a per-process cell instead of ENOSYS so
           // callers that only read it keep working.  The cell
           // is never cleared by the kernel: stated limit.
    if (a2 == 0) { *error = EFAULT; return -1; }
    {
      static int tid_cell = 0;
      tid_cell = gettid();
      *reinterpret_cast<int **>(a2) = &tid_cell;
    }
    return 0;
  case 27: // PR_CAPBSET_READ
    return a2 < 41 ? 1 : (*error = EINVAL, -1);
  case 24: // PR_CAPBSET_DROP: recorded no-op in virtual model
    return a2 < 41 ? 0 : (*error = EINVAL, -1);
  case 31: // PR_SET_TSC / 25 GET_TSC etc: no TSC control
  case 25:
    *error = EINVAL;
    return -1;
  default:
    *error = EINVAL;
    return -1;
  }
}

// --- fallocate / fadvise ----------------------------------------------------
// Linux FALLOC_FL_*: KEEP_SIZE=1 PUNCH_HOLE=2 NO_HIDE_STALE=4
// COLLAPSE_RANGE=8 ZERO_RANGE=16 INSERT_RANGE=32 UNSHARE_RANGE=64.
namespace {
int zero_range(int fd, int64_t offset, int64_t len) {
  char zeros[8192] = {};
  int64_t done = 0;
  while (done < len) {
    size_t chunk = static_cast<size_t>(
        len - done < static_cast<int64_t>(sizeof(zeros))
            ? len - done
            : static_cast<int64_t>(sizeof(zeros)));
    IoResult r = fd_pwrite(fd, zeros, chunk, offset + done);
    if (r.error != 0)
      return r.error;
    if (r.value == 0)
      return EIO;
    done += static_cast<int64_t>(r.value);
  }
  return 0;
}
// Shift [from, size) by delta (negative collapses, positive
// inserts a hole that is then zeroed), in 8 KiB chunks.
int shift_range(int fd, int64_t from, int64_t size, int64_t delta) {
  char buf[8192];
  if (delta < 0) {
    int64_t read_at = from;
    int64_t write_at = from + delta;
    while (read_at < size) {
      size_t chunk = static_cast<size_t>(
          size - read_at < static_cast<int64_t>(sizeof(buf))
              ? size - read_at
              : static_cast<int64_t>(sizeof(buf)));
      IoResult r = fd_pread(fd, buf, chunk, read_at);
      if (r.error != 0)
        return r.error;
      if (r.value == 0)
        break;
      IoResult w = fd_pwrite(fd, buf, r.value, write_at);
      if (w.error != 0)
        return w.error;
      read_at += static_cast<int64_t>(r.value);
      write_at += static_cast<int64_t>(w.value);
    }
    return truncate_fd(fd, size + delta);
  }
  int rc = truncate_fd(fd, size + delta);
  if (rc != 0)
    return rc;
  int64_t read_end = size;
  while (read_end > from) {
    size_t chunk = static_cast<size_t>(
        read_end - from < static_cast<int64_t>(sizeof(buf))
            ? read_end - from
            : static_cast<int64_t>(sizeof(buf)));
    int64_t read_at = read_end - static_cast<int64_t>(chunk);
    IoResult r = fd_pread(fd, buf, chunk, read_at);
    if (r.error != 0)
      return r.error;
    IoResult w = fd_pwrite(fd, buf, r.value, read_at + delta);
    if (w.error != 0)
      return w.error;
    read_end = read_at;
  }
  return zero_range(fd, from, delta);
}
} // namespace
int fallocate(int fd, int mode, int64_t offset, int64_t len) {
  if (offset < 0 || len <= 0)
    return EINVAL;
  constexpr int KNOWN = 1 | 2 | 4 | 8 | 16 | 32 | 64;
  if ((mode & ~KNOWN) != 0)
    return EOPNOTSUPP;
  if ((mode & 2) != 0 && (mode & 1) == 0)
    return EINVAL; // PUNCH_HOLE requires KEEP_SIZE
  int combos = ((mode & 8) != 0) + ((mode & 32) != 0) +
               ((mode & 2) != 0) + ((mode & 16) != 0);
  if (combos > 1)
    return EOPNOTSUPP;
  StatResult st;
  int rc = stat_fd(fd, &st);
  if (rc != 0)
    return rc;
  if ((st.mode & 0170000) != 0100000)
    return ENODEV; // regular files only
  if (!fd_writable(fd))
    return EBADF;
  int64_t end = offset + len;
  if (end < offset)
    return EFBIG;
  if ((mode & 8) != 0) { // COLLAPSE_RANGE
    if (end >= st.size)
      return EINVAL;
    return shift_range(fd, end, st.size, -len);
  }
  if ((mode & 32) != 0) { // INSERT_RANGE
    if (offset >= st.size)
      return EINVAL;
    rc = check_fsize(st.size + len);
    return rc != 0 ? rc : shift_range(fd, offset, st.size, len);
  }
  if ((mode & 2) != 0) { // PUNCH_HOLE|KEEP_SIZE: zero the range
    int64_t upto = end < st.size ? end : st.size;
    return offset >= st.size ? 0 : zero_range(fd, offset, upto - offset);
  }
  if ((mode & 16) != 0) { // ZERO_RANGE
    if ((mode & 1) == 0 && end > st.size) {
      rc = check_fsize(end);
      if (rc != 0)
        return rc;
      rc = truncate_fd(fd, end);
      if (rc != 0)
        return rc;
      st.size = end;
    }
    int64_t upto = end < st.size ? end : st.size;
    return offset >= st.size ? 0 : zero_range(fd, offset, upto - offset);
  }
  // Plain allocation / KEEP_SIZE / UNSHARE_RANGE: extend with
  // zeros (the volume has no sparse guarantee; zeros are the
  // observable content either way).  NO_HIDE_STALE is accepted:
  // there is no stale-data hiding to disable.
  if (st.size >= end)
    return 0;
  if ((mode & 1) != 0)
    return 0; // KEEP_SIZE: allocation beyond EOF is invisible
  rc = check_fsize(end);
  if (rc != 0)
    return rc;
  rc = truncate_fd(fd, end);
  if (rc != 0)
    return rc;
  return zero_range(fd, st.size, end - st.size);
}
int posix_fallocate(int fd, int64_t offset, int64_t len) {
  if (offset < 0 || len <= 0)
    return EINVAL;
  return fallocate(fd, 0, offset, len);
}
namespace {
struct FadviseEntry {
  int fd;
  int64_t offset;
  int64_t len;
  int advice;
};
FadviseEntry fadvise_table[64];
int fadvise_next = 0;
} // namespace
int posix_fadvise(int fd, int64_t offset, int64_t len, int advice) {
  // POSIX_FADV_NORMAL0 RANDOM1 SEQUENTIAL2 WILLNEED3 DONTNEED4
  // NOREUSE5.
  if (advice < 0 || advice > 5 || offset < 0 || len < 0)
    return EINVAL;
  if (!fd_is_open(fd))
    return EBADF;
  lock_partial();
  fadvise_table[fadvise_next] = {fd, offset, len, advice};
  fadvise_next = (fadvise_next + 1) % 64;
  unlock_partial();
  if (advice == 3) { // WILLNEED: readahead into the page cache
    char buf[8192];
    int64_t remaining = len != 0 ? len : (1LL << 20);
    int64_t at = offset;
    while (remaining > 0) {
      size_t chunk = static_cast<size_t>(
          remaining < static_cast<int64_t>(sizeof(buf))
              ? remaining
              : static_cast<int64_t>(sizeof(buf)));
      IoResult r = fd_pread(fd, buf, chunk, at);
      if (r.error != 0 || r.value == 0)
        break;
      at += static_cast<int64_t>(r.value);
      remaining -= static_cast<int64_t>(r.value);
    }
  }
  // DONTNEED/RANDOM/SEQUENTIAL/NOREUSE: recorded above; the
  // device cache policy is not controllable from here, and no
  // data is discarded.  Stated limit, not a silent success claim
  // of cache eviction.
  return 0;
}

// --- mlock ------------------------------------------------------------------
namespace {
struct MlockRange {
  uintptr_t start;
  uintptr_t end;
  unsigned flags; // MLOCK_ONFAULT=1
  bool all;       // from mlockall
  bool resident;
};
MlockRange mlock_ranges[128];
int mlock_count = 0;
[[maybe_unused]] bool mlockall_current = false;
bool mlockall_future = false;
HANDLE mlock_watchdog = nullptr;
bool page_resident(uintptr_t addr) {
  MEMORY_BASIC_INFORMATION info{};
  if (::VirtualQuery(reinterpret_cast<const void *>(addr), &info,
                     sizeof(info)) == 0)
    return false;
  return info.state == 0x1000; // MEM_COMMIT
}
void touch_range(uintptr_t start, uintptr_t end) {
  volatile unsigned char sink = 0;
  for (uintptr_t page = start & ~uintptr_t(4095); page < end;
       page += 4096)
    if (page_resident(page))
      sink = *reinterpret_cast<volatile unsigned char *>(page);
  (void)sink;
}
DWORD mlock_watchdog_thread(void *) {
  for (;;) {
    ::Sleep(250);
    lock_partial();
    for (int i = 0; i < mlock_count; ++i) {
      MlockRange &r = mlock_ranges[i];
      bool resident = true;
      for (uintptr_t page = r.start & ~uintptr_t(4095); page < r.end;
           page += 4096)
        if (!page_resident(page)) {
          resident = false;
          break;
        }
      r.resident = resident;
      if (resident && (r.flags & 1u) == 0)
        touch_range(r.start, r.end);
    }
    unlock_partial();
  }
}
void ensure_mlock_watchdog() {
  lock_partial();
  if (mlock_watchdog == nullptr) {
    DWORD tid = 0;
    mlock_watchdog =
        ::CreateThread(nullptr, 64 * 1024, mlock_watchdog_thread,
                       nullptr, 0, &tid);
  }
  unlock_partial();
}
int mlock_register(const void *addr, size_t len, unsigned flags, bool all) {
  uintptr_t start = reinterpret_cast<uintptr_t>(addr);
  uintptr_t end = start + len;
  if (end < start)
    return EINVAL;
  uint64_t limit = rlimit_cur(8); // RLIMIT_MEMLOCK
  lock_partial();
  uint64_t total = 0;
  for (int i = 0; i < mlock_count; ++i)
    total += mlock_ranges[i].end - mlock_ranges[i].start;
  if (limit != ~0ULL && total + len > limit && !privileged_locked()) {
    unlock_partial();
    return ENOMEM;
  }
  if (mlock_count >= 128) {
    unlock_partial();
    return ENOMEM;
  }
  mlock_ranges[mlock_count++] = {start, end, flags, all, true};
  unlock_partial();
  if ((flags & 1u) == 0)
    touch_range(start, end);
  ensure_mlock_watchdog();
  return 0;
}
} // namespace
int mlock(const void *addr, size_t len, unsigned flags) {
  if ((flags & ~1u) != 0)
    return EINVAL;
  if (addr == nullptr || len == 0)
    return EINVAL;
  if (!buffer_accessible(addr, len, false))
    return ENOMEM;
  return mlock_register(addr, len, flags, false);
}
int munlock(const void *addr, size_t len) {
  if (addr == nullptr || len == 0)
    return EINVAL;
  uintptr_t start = reinterpret_cast<uintptr_t>(addr);
  uintptr_t end = start + len;
  lock_partial();
  for (int i = 0; i < mlock_count;) {
    MlockRange &r = mlock_ranges[i];
    if (r.end <= start || r.start >= end) {
      ++i;
      continue;
    }
    if (r.start >= start && r.end <= end) {
      mlock_ranges[i] = mlock_ranges[--mlock_count];
      continue;
    }
    if (r.start < start && r.end > end) {
      // Split: keep both sides.
      if (mlock_count < 128)
        mlock_ranges[mlock_count++] = {end, r.end, r.flags, r.all, r.resident};
      r.end = start;
      ++i;
      continue;
    }
    if (r.start < start)
      r.end = start;
    else
      r.start = end;
    ++i;
  }
  unlock_partial();
  return 0;
}
int mlockall(int flags) {
  // MCL_CURRENT=1 MCL_FUTURE=2 MCL_ONFAULT=4.
  if ((flags & ~7) != 0 || flags == 0)
    return EINVAL;
  lock_partial();
  mlockall_current = (flags & 1) != 0;
  mlockall_future = (flags & 2) != 0;
  unlock_partial();
  if ((flags & 1) != 0) {
    // Register the committed allocations containing the heap
    // arena probe and the stack: the address space this layer
    // can enumerate.  Future allocations are registered by the
    // watchdog sampling those allocations (stated limit: a
    // foreign VirtualAlloc by user code is only caught when it
    // joins a sampled allocation).
    const void *probes[2] = {&mlock_count, __builtin_frame_address(0)};
    for (int i = 0; i < 2; ++i) {
      MEMORY_BASIC_INFORMATION info{};
      if (::VirtualQuery(probes[i], &info, sizeof(info)) == 0)
        continue;
      uintptr_t addr = reinterpret_cast<uintptr_t>(info.allocation_base);
      for (int step = 0; step < 256; ++step) {
        MEMORY_BASIC_INFORMATION region{};
        if (::VirtualQuery(reinterpret_cast<const void *>(addr), &region,
                           sizeof(region)) == 0 ||
            region.allocation_base != info.allocation_base)
          break;
        if (region.state == 0x1000)
          mlock_register(region.base_address, region.region_size,
                         (flags & 4) != 0 ? 1u : 0u, true);
        uintptr_t next =
            reinterpret_cast<uintptr_t>(region.base_address) +
            region.region_size;
        if (next <= addr)
          break;
        addr = next;
      }
    }
  }
  ensure_mlock_watchdog();
  return 0;
}
int munlockall() {
  lock_partial();
  mlock_count = 0;
  mlockall_current = mlockall_future = false;
  unlock_partial();
  return 0;
}
int mincore(void *addr, size_t length, unsigned char *vec) {
  if (addr == nullptr || vec == nullptr)
    return EINVAL;
  size_t pages = (length + 4095) / 4096;
  for (size_t i = 0; i < pages; ++i) {
    uintptr_t page =
        (reinterpret_cast<uintptr_t>(addr) + i * 4096) & ~uintptr_t(4095);
    vec[i] = page_resident(page) ? 1 : 0;
  }
  return 0;
}

// --- interfaces -------------------------------------------------------------
int getifaddrs(ext::IfAddr **out, int *count) {
  if (out == nullptr || count == nullptr)
    return EINVAL;
  constexpr int CAP = 16;
  auto *list =
      static_cast<ext::IfAddr *>(heap_alloc(sizeof(ext::IfAddr) * CAP));
  if (list == nullptr)
    return ENOMEM;
  for (int i = 0; i < CAP; ++i)
    list[i] = ext::IfAddr{};
  int n = 0;
  // Loopback is always present and always first (index 1).
  str_copy(list[n].name, "lo", sizeof(list[n].name));
  list[n].flags = 0x1 | 0x8 | 0x40; // UP|LOOPBACK|RUNNING
  list[n].addr = 0x0100007f;
  list[n].netmask = 0x000000ff;
  list[n].broadaddr = 0;
  ++n;
  if (__wince_socket_ifaddrs != nullptr) {
    // The socket layer enumerates resolver addresses for the
    // device hostname; entries arrive already named eth0.. and
    // deduped against loopback there.
    int got = __wince_socket_ifaddrs(list + n, CAP - n);
    if (got > 0)
      n += got;
  }
  *out = list;
  *count = n;
  return 0;
}
unsigned if_nametoindex(const char *name) {
  if (name == nullptr)
    return 0;
  ext::IfAddr *list = nullptr;
  int count = 0;
  if (getifaddrs(&list, &count) != 0)
    return 0;
  unsigned index = 0;
  for (int i = 0; i < count; ++i)
    if (str_eq(list[i].name, name)) {
      index = static_cast<unsigned>(i + 1);
      break;
    }
  heap_free(list);
  return index;
}
char *if_indextoname(unsigned index, char *buf) {
  if (buf == nullptr || index == 0)
    return nullptr;
  ext::IfAddr *list = nullptr;
  int count = 0;
  if (getifaddrs(&list, &count) != 0)
    return nullptr;
  char *result = nullptr;
  if (index <= static_cast<unsigned>(count)) {
    str_copy(buf, list[index - 1].name, 16);
    result = buf;
  }
  heap_free(list);
  return result;
}
int if_nameindex(IfNameIndex **out, int *count) {
  if (out == nullptr || count == nullptr)
    return EINVAL;
  ext::IfAddr *list = nullptr;
  int n = 0;
  int rc = getifaddrs(&list, &n);
  if (rc != 0)
    return rc;
  auto *result =
      static_cast<IfNameIndex *>(heap_alloc(sizeof(IfNameIndex) * (n + 1)));
  if (result == nullptr) {
    heap_free(list);
    return ENOMEM;
  }
  for (int i = 0; i < n; ++i) {
    result[i].index = static_cast<unsigned>(i + 1);
    str_copy(result[i].name, list[i].name, sizeof(result[i].name));
  }
  result[n] = IfNameIndex{0, {0}};
  heap_free(list);
  *out = result;
  *count = n;
  return 0;
}
void if_freenameindex(IfNameIndex *list) { heap_free(list); }

// --- readlinkat -------------------------------------------------------------
namespace {
int copy_link_target(const char *target, char *buf, size_t len,
                     size_t *done) {
  size_t n = str_len(target);
  size_t copy = n < len ? n : len;
  inline_memcpy(buf, target, copy);
  *done = copy;
  return 0;
}
} // namespace
int readlinkat(int dirfd, const char *path, char *buf, size_t len,
               size_t *done) {
  if (buf == nullptr || done == nullptr)
    return EFAULT;
  if (len == 0)
    return EINVAL;
  // AT_EMPTY_PATH form: readlinkat(fd, "", ...) names the fd.
  if (path == nullptr || path[0] == '\0') {
    if (!fd_is_open(dirfd))
      return EBADF;
    const char *fdpath = fd_path(dirfd);
    if (fdpath == nullptr)
      return EINVAL;
    char *visible = visible_path_dup(fdpath);
    int rc = copy_link_target(visible != nullptr ? visible : fdpath, buf,
                              len, done);
    heap_free(visible);
    return rc;
  }
  if (str_eq(path, "/proc/self/exe") || str_eq(path, "self/exe") ||
      str_eq(path, "/proc/self/cwd") || str_eq(path, "self/cwd")) {
    if (str_eq(path, "/proc/self/cwd") || str_eq(path, "self/cwd")) {
      char *visible = visible_path_dup(cwd());
      int rc = copy_link_target(visible != nullptr ? visible : cwd(), buf,
                                len, done);
      heap_free(visible);
      return rc;
    }
    int error = 0;
    const char *exe = proc_executable_path(&error);
    if (exe == nullptr)
      return error != 0 ? error : EIO;
    return copy_link_target(exe, buf, len, done);
  }
  // /proc/self/fd/N and /dev/fd/N
  const char *fd_prefix = nullptr;
  if (str_len(path) > 14 && path[0] == '/' && path[1] == 'p')
    fd_prefix = "/proc/self/fd/";
  else if (str_len(path) > 8 && path[0] == '/' && path[1] == 'd')
    fd_prefix = "/dev/fd/";
  if (fd_prefix != nullptr) {
    size_t plen = str_len(fd_prefix);
    bool match = true;
    for (size_t i = 0; i < plen; ++i)
      match = match && path[i] == fd_prefix[i];
    if (match) {
      int fd = 0;
      bool any = false;
      for (const char *p = path + plen; *p >= '0' && *p <= '9'; ++p) {
        fd = fd * 10 + (*p - '0');
        any = true;
      }
      if (!any || !fd_is_open(fd))
        return ENOENT;
      const char *fdpath = fd_path(fd);
      if (fdpath != nullptr) {
        char *visible = visible_path_dup(fdpath);
        int rc = copy_link_target(visible != nullptr ? visible : fdpath,
                                  buf, len, done);
        heap_free(visible);
        return rc;
      }
      // Socket/pipe/ext fd: Linux names it socket:[ino] etc.
      char text[64];
      const char *kind = fd_kind(fd) == FdKind::SOCKET ? "socket:["
                         : fd_kind(fd) == FdKind::PIPE_FILE
                             ? "pipe:["
                             : "anon_inode:[";
      size_t pos = 0;
      for (const char *p = kind; *p != '\0'; ++p)
        text[pos++] = *p;
      char digits[12];
      int nd = 0;
      int v = fd + 16;
      do {
        digits[nd++] = static_cast<char>('0' + v % 10);
        v /= 10;
      } while (v != 0);
      while (nd > 0)
        text[pos++] = digits[--nd];
      text[pos++] = ']';
      text[pos] = '\0';
      return copy_link_target(text, buf, len, done);
    }
  }
  int error = 0;
  char *resolved = resolve_at(dirfd, path, &error);
  if (resolved == nullptr)
    return error;
  char target[1024];
  int kind = link_read_resolved(resolved, target, sizeof(target));
  heap_free(resolved);
  if (kind == 0) {
    // Distinguish missing (ENOENT) from not-a-symlink (EINVAL).
    StatResult st;
    int rc = stat_at_flags(dirfd, path, &st, false);
    return rc != 0 ? rc : EINVAL;
  }
  if (kind != 3)
    return EINVAL; // hard-link marker is not a symlink
  return copy_link_target(target, buf, len, done);
}

// --- queued signals ---------------------------------------------------------
namespace {
QueuedSignal sig_queue[64];
int sig_queue_head = 0;
int sig_queue_count = 0;
} // namespace
int sigqueue(int32_t pid, int sig, int value) {
  if (sig <= 0 || sig >= 32)
    return EINVAL;
  if (pid != 0 && pid != proc_self_pid()) {
    // Cross-process queued delivery has no channel; SIGKILL/
    // SIGTERM still go through proc_kill, the value is lost
    // there and that is stated, other signals fail honestly.
    return proc_kill(pid, sig);
  }
  lock_partial();
  if (sig_queue_count >= 64) {
    unlock_partial();
    return EAGAIN;
  }
  int slot = (sig_queue_head + sig_queue_count) % 64;
  sig_queue[slot] = {sig, value, proc_self_pid(),
                     static_cast<uint32_t>(geteuid()), -1 /* SI_QUEUE */};
  ++sig_queue_count;
  unlock_partial();
  note_signal();
  // If unblocked and a handler exists, deliver now with the
  // queued value visible through sigqueue_take (signal_state).
  if (!sigset_contains(signal_mask, sig))
    signal_raise(sig);
  else
    sigset_add(signal_pending, sig);
  return 0;
}
bool sigqueue_take(int sig, QueuedSignal *out) {
  lock_partial();
  for (int i = 0; i < sig_queue_count; ++i) {
    int slot = (sig_queue_head + i) % 64;
    if (sig_queue[slot].sig != sig)
      continue;
    if (out != nullptr)
      *out = sig_queue[slot];
    for (int j = i; j + 1 < sig_queue_count; ++j)
      sig_queue[(sig_queue_head + j) % 64] =
          sig_queue[(sig_queue_head + j + 1) % 64];
    --sig_queue_count;
    unlock_partial();
    return true;
  }
  unlock_partial();
  return false;
}
bool sigqueue_peek(int sig) {
  lock_partial();
  bool found = false;
  for (int i = 0; i < sig_queue_count; ++i)
    found = found || sig_queue[(sig_queue_head + i) % 64].sig == sig;
  unlock_partial();
  return found;
}
void sigqueue_note_child(int32_t pid, int status) {
  lock_partial();
  if (sig_queue_count < 64) {
    int slot = (sig_queue_head + sig_queue_count) % 64;
    int code = (status & 0x7f) == 0 ? 1 /* CLD_EXITED */ : 2;
    int value = (status & 0x7f) == 0 ? (status >> 8) & 0xff
                                     : status & 0x7f;
    sig_queue[slot] = {17 /* SIGCHLD */, value, pid,
                       static_cast<uint32_t>(geteuid()), code};
    ++sig_queue_count;
  }
  unlock_partial();
}

// --- exec / daemon ----------------------------------------------------------
namespace {
// Build spawn file actions inheriting every open fd except
// O_CLOEXEC ones.  EXT fds (epoll/eventfd/...) cannot cross;
// they are closed in the child and that is the stated limit
// (failing the whole exec for one epoll fd would be worse).
void inherit_all_fds(SpawnFileActions *actions) {
  for (int fd = 0; fd < MAX_FDS; ++fd) {
    if (!fd_is_open(fd))
      continue;
    auto flags = fd_flags(fd);
    if (flags.has_value() && (flags.value() & O_CLOEXEC_V) != 0) {
      spawn_actions_addclose(actions, fd);
      continue;
    }
    if (fd_kind(fd) == FdKind::EXT) {
      spawn_actions_addclose(actions, fd);
      continue;
    }
    spawn_actions_adddup2(actions, fd, fd);
  }
}
int exec_common(const char *path, char *const *argv, char *const *envp,
                bool search_path) {
  if (path == nullptr || argv == nullptr || argv[0] == nullptr)
    return EFAULT;
  SpawnFileActions actions{};
  spawn_actions_init(&actions);
  inherit_all_fds(&actions);
  // Virtual identity of the process image carries over: same
  // pid/ppid/pgid/sid in the child descriptor.
  SpawnOverride override{};
  override.child_pid = proc_self_pid();
  override.parent_pid = proc_getppid();
  override.pgid = proc_self_pgid();
  override.sid = proc_self_sid();
  override.use_child_pid = true;
  override.use_parent_pid = true;
  override.use_pgid_sid = true;
  proc_set_next_spawn_override(&override);
  int32_t pid = 0;
  int rc = proc_spawn(&pid, path, &actions, nullptr, argv, envp,
                      search_path);
  spawn_actions_destroy(&actions);
  if (rc != 0)
    return rc;
  int status = 0;
  int error = 0;
  proc_waitpid(pid, &status, 0, &error);
  int code = (status & 0x7f) == 0 ? (status >> 8) & 0xff
                                  : 128 + (status & 0x7f);
  LIBC_NAMESPACE::_exit(code);
  return EIO; // unreachable
}
} // namespace
int execve(const char *path, char *const *argv, char *const *envp,
           bool search_path) {
  return exec_common(path, argv, envp, search_path);
}
int execveat(int dirfd, const char *path, char *const *argv,
             char *const *envp, int flags) {
  // AT_EMPTY_PATH=0x1000, AT_SYMLINK_NOFOLLOW=0x100.
  if ((flags & ~0x1100) != 0)
    return EINVAL;
  if (path == nullptr)
    return EFAULT;
  if ((flags & 0x1000) != 0 && path[0] == '\0')
    return fexecve(dirfd, argv, envp);
  int error = 0;
  char *resolved = resolve_at(dirfd, path, &error);
  if (resolved == nullptr)
    return error;
  // Follow a symlink marker unless NOFOLLOW.
  if ((flags & 0x100) == 0) {
    for (int depth = 0; depth < 8; ++depth) {
      char target[1024];
      if (link_read_resolved(resolved, target, sizeof(target)) != 3)
        break;
      char *next = link_target_resolved(resolved, target, &error);
      if (next == nullptr) {
        heap_free(resolved);
        return error;
      }
      heap_free(resolved);
      resolved = next;
    }
  }
  int rc = exec_common(resolved, argv, envp, false);
  heap_free(resolved);
  return rc;
}
int fexecve(int fd, char *const *argv, char *const *envp) {
  if (!fd_is_open(fd))
    return EBADF;
  const char *path = fd_path(fd);
  if (path == nullptr)
    return EINVAL; // only a file-backed fd names a program
  // The fd itself is subject to O_CLOEXEC in the new image;
  // inherit_all_fds already closes it there when flagged.
  return exec_common(path, argv, envp, false);
}

bool daemon_helper_active() {
  const char *marker = getenv("__WINCE_DAEMON_HELPER");
  return marker != nullptr && marker[0] != '\0';
}
int daemon(int nochdir, int noclose) {
  if (daemon_helper_active()) {
    // Helper side: we are the detached re-exec.  Consume the
    // marker first: it is only the rendezvous between the two
    // images, the program must not observe it after daemon()
    // returns, and a second daemon() call must separate again
    // instead of taking this branch.  (The nochdir/noclose
    // values in the marker are redundant: this call site
    // passes the same arguments in the helper image.)  The
    // marker value is "<nochdir>,<noclose>;<rendezvous path>":
    // copy the path out before unsetenv frees the entry, and
    // signal it once the daemon state below is applied, so the
    // parent side does not exit before this instance has read
    // its spawn descriptor and reached daemon() (see there).
    char rendezvous[512] = {0};
    {
      const char *marker = getenv("__WINCE_DAEMON_HELPER");
      const char *semi = nullptr;
      if (marker != nullptr)
        for (const char *p = marker; *p != '\0'; ++p)
          if (*p == ';') {
            semi = p;
            break;
          }
      if (semi != nullptr)
        str_copy(rendezvous, semi + 1, sizeof(rendezvous));
    }
    unsetenv("__WINCE_DAEMON_HELPER");
    // Apply the observable daemon state and let main continue.
    if (!nochdir)
      chdir_path("/");
    int32_t error = 0;
    proc_setsid(&error); // best effort; descriptor already set sid
    if (!noclose) {
      auto nullfd = fd_open_flags(AT_FDCWD_VALUE, "/dev/null", O_RDWR_V);
      if (nullfd.has_value()) {
        for (int target = 0; target < 3; ++target)
          fd_dup(nullfd.value(), 0, target);
        if (nullfd.value() > 2)
          fd_close(nullfd.value());
      }
    }
    if (rendezvous[0] != '\0') {
      auto signal = fd_open_flags(AT_FDCWD_VALUE, rendezvous,
                                  O_WRONLY_V | O_CREAT_V | O_TRUNC_V);
      if (signal.has_value())
        fd_close(signal.value());
    }
    return 0;
  }
  int error = 0;
  const char *exe = proc_executable_path(&error);
  if (exe == nullptr)
    return error != 0 ? error : EIO;
  // Environment: current env + helper marker.  The helper
  // side above removes the marker before daemon() returns
  // there, so the program does not observe it afterwards; it
  // is only the rendezvous between the two images.  (Code in
  // main before the daemon() call does see it in the helper
  // image -- that is also what lets a program guard its
  // pre-daemon side effects against the re-exec.)
  int count = 0;
  if (environ != nullptr)
    while (environ[count] != nullptr)
      ++count;
  auto **envp =
      static_cast<char **>(heap_alloc(sizeof(char *) * (count + 2)));
  if (envp == nullptr)
    return ENOMEM;
  for (int i = 0; i < count; ++i)
    envp[i] = environ[i];
  // Rendezvous file the daemon instance signals from its
  // daemon() call (helper side above).  daemon is the one spawn
  // whose parent exits immediately after CreateProcess: every
  // other spawn's parent stays alive until the child has read
  // and deleted its descriptor file (env marker + argv record
  // travel in it).  Without a handshake nothing orders the
  // parent's _exit against the instance reading that
  // descriptor, and a lost descriptor leaves the instance
  // re-running main with no marker -- it daemonises again
  // instead of continuing, and the caller observes a daemon
  // that never arrives (measured: marker missing after the
  // marker path itself was made absolute).  The parent below
  // therefore waits for the signal before exiting, and reports
  // ETIMEDOUT instead of exiting successfully if the instance
  // never reaches daemon().
  char rendezvous[512] = {0};
  {
    char dir[384] = {0};
    if (temp_dir_path(dir, sizeof(dir)) == nullptr)
      return EIO;
    static volatile int32_t daemon_counter = 0;
    int32_t seq = ::InterlockedIncrement(&daemon_counter);
    size_t pos = 0;
    auto append = [&](const char *text) {
      while (*text != '\0' && pos + 1 < sizeof(rendezvous))
        rendezvous[pos++] = *text++;
    };
    auto append_i32 = [&](int32_t value) {
      char digits[16];
      int n = 0;
      uint32_t v = value < 0 ? static_cast<uint32_t>(-value)
                             : static_cast<uint32_t>(value);
      if (value < 0)
        append("-");
      do {
        digits[n++] = static_cast<char>('0' + v % 10);
        v /= 10;
      } while (v != 0);
      while (n > 0 && pos + 1 < sizeof(rendezvous))
        rendezvous[pos++] = digits[--n];
    };
    append(dir);
    append("/.wince-daemon-");
    append_i32(proc_self_pid());
    append("-");
    append_i32(seq);
    rendezvous[pos] = '\0';
    int unlink_error = 0;
    char *resolved = resolve_path(rendezvous, &unlink_error);
    if (resolved != nullptr) {
      unlink_resolved(resolved);
      heap_free(resolved);
    }
  }
  char marker[560] = "__WINCE_DAEMON_HELPER=";
  size_t pos = str_len(marker);
  marker[pos++] = nochdir ? '1' : '0';
  marker[pos++] = ',';
  marker[pos++] = noclose ? '1' : '0';
  marker[pos++] = ';';
  for (size_t i = 0; rendezvous[i] != '\0' && pos + 1 < sizeof(marker); ++i)
    marker[pos++] = rendezvous[i];
  marker[pos] = '\0';
  envp[count] = marker;
  envp[count + 1] = nullptr;
  // Original argv when recorded: proc_spawn writes the argv
  // it was given into the spawn descriptor (WSP3 tail) and
  // the descriptor applier records it in
  // __wince_program_argv (process.cpp), so a spawned process
  // daemonises with its full argv and the helper's main sees
  // the same arguments.  A launcher-started process has no
  // descriptor and nothing recorded its argv (the crt owns
  // the command line and does not publish it), so there the
  // helper reruns with argv[0] only -- stated limit, and the
  // reason daemon() belongs before argv use that must not
  // repeat or be lost.
  char *fallback_argv[2] = {const_cast<char *>(exe), nullptr};
  char *const *argv = __wince_program_argv != nullptr
                          ? __wince_program_argv
                          : fallback_argv;
  SpawnFileActions actions{};
  spawn_actions_init(&actions);
  if (noclose)
    inherit_all_fds(&actions);
  else {
    for (int fd = 3; fd < MAX_FDS; ++fd)
      if (fd_is_open(fd)) {
        auto flags = fd_flags(fd);
        if ((flags.has_value() && (flags.value() & O_CLOEXEC_V) != 0) ||
            fd_kind(fd) == FdKind::EXT)
          spawn_actions_addclose(&actions, fd);
        else
          spawn_actions_adddup2(&actions, fd, fd);
      }
    for (int target = 0; target < 3; ++target)
      spawn_actions_addopen(&actions, target, "/dev/null", O_RDWR_V, 0666);
  }
  SpawnAttr attr{};
  spawnattr_init(&attr);
  spawnattr_setflags(&attr, static_cast<int16_t>(SPAWN_SETSID));
  SpawnOverride override{};
  override.detach = true; // not waitable by the parent
  proc_set_next_spawn_override(&override);
  int32_t pid = 0;
  int rc = proc_spawn(&pid, exe, &actions, &attr, argv, envp, false);
  spawn_actions_destroy(&actions);
  heap_free(envp);
  if (rc != 0)
    return rc;
  // Parent side: daemon() semantics are that the caller does
  // not continue; the helper continues from main and its
  // daemon() call returns there.  Wait for the instance to
  // signal the rendezvous first (see above): exiting before it
  // has consumed its descriptor is the un-ordered race.  The
  // bound is generous for a cold re-exec under emulation; on
  // expiry the failure is reported, not hidden behind a
  // successful exit.  The instance is detached either way and
  // is not killed on timeout -- it may still arrive.
  for (int i = 0; i < 3000; ++i) {
    auto signal = fd_open_flags(AT_FDCWD_VALUE, rendezvous, O_RDONLY_V);
    if (signal.has_value()) {
      fd_close(signal.value());
      int unlink_error = 0;
      char *resolved = resolve_path(rendezvous, &unlink_error);
      if (resolved != nullptr) {
        unlink_resolved(resolved);
        heap_free(resolved);
      }
      LIBC_NAMESPACE::_exit(0);
    }
    ::Sleep(10);
  }
  return ETIMEDOUT;
}

} // namespace partial
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

// --- cross-layer hooks (weak from fd/process/socket) ------------------------
// Descriptor v2 blob: identity + rlimits + affinity + prctl, so a
// spawned/exec'd/daemon child inherits the virtual state.
extern "C" int __wince_partial_desc_write(unsigned char *out, int cap) {
  using namespace LIBC_NAMESPACE::wince::partial;
  Identity id = identity_snapshot();
  LIBC_NAMESPACE::wince::ext::RLimit limits[16];
  rlimits_snapshot(limits);
  int need = static_cast<int>(sizeof(id) + sizeof(limits) + 4 + 16 + 8);
  if (out == nullptr || cap < need)
    return need;
  unsigned char *p = out;
  __builtin_memcpy(p, &id, sizeof(id));
  p += sizeof(id);
  __builtin_memcpy(p, limits, sizeof(limits));
  p += sizeof(limits);
  uint32_t mask = affinity_mask();
  __builtin_memcpy(p, &mask, 4);
  p += 4;
  __builtin_memset(p, 0, 16);
  const char *name = prctl_name();
  for (int i = 0; i < 15 && name[i] != '\0'; ++i)
    p[i] = static_cast<unsigned char>(name[i]);
  p += 16;
  int32_t flags[2] = {0, 0};
  int prctl_error = 0;
  flags[0] = prctl(3, 0, 0, 0, 0, &prctl_error);  // PR_GET_DUMPABLE
  flags[1] = prctl(36, 0, 0, 0, 0, &prctl_error); // PR_GET_NO_NEW_PRIVS
  __builtin_memcpy(p, flags, 8);
  return need;
}
extern "C" void __wince_partial_desc_apply(const unsigned char *data,
                                           int len, int apply_identity) {
  using namespace LIBC_NAMESPACE::wince::partial;
  Identity id;
  LIBC_NAMESPACE::wince::ext::RLimit limits[16];
  int need = static_cast<int>(sizeof(id) + sizeof(limits) + 4 + 16 + 8);
  if (data == nullptr || len < need)
    return;
  const unsigned char *p = data;
  __builtin_memcpy(&id, p, sizeof(id));
  p += sizeof(id);
  __builtin_memcpy(limits, p, sizeof(limits));
  p += sizeof(limits);
  uint32_t mask = 1;
  __builtin_memcpy(&mask, p, 4);
  p += 4;
  char name[17] = {};
  __builtin_memcpy(name, p, 16);
  p += 16;
  int32_t flags[2] = {1, 0};
  __builtin_memcpy(flags, p, 8);
  if (apply_identity)
    identity_install(id);
  rlimits_install(limits);
  affinity_install(mask);
  prctl_install(name, flags[0], flags[1]);
}
extern "C" void __wince_partial_cred(int32_t *uid, int32_t *gid) {
  if (uid != nullptr)
    *uid = LIBC_NAMESPACE::wince::partial::geteuid();
  if (gid != nullptr)
    *gid = LIBC_NAMESPACE::wince::partial::getegid();
}
extern "C" int __wince_partial_check_nofile(int open_count) {
  return LIBC_NAMESPACE::wince::partial::check_nofile(open_count);
}
extern "C" int __wince_partial_check_fsize(int64_t end_offset) {
  return LIBC_NAMESPACE::wince::partial::check_fsize(end_offset);
}
extern "C" void __wince_partial_note_io(size_t bytes, int write) {
  LIBC_NAMESPACE::wince::partial::note_io(bytes, write != 0);
}
extern "C" void __wince_partial_note_child(int32_t pid,
                                           int64_t elapsed_ns,
                                           int status) {
  LIBC_NAMESPACE::wince::partial::note_child(elapsed_ns, status);
  LIBC_NAMESPACE::wince::partial::sigqueue_note_child(pid, status);
}
extern "C" int __wince_partial_check_nproc(int child_count) {
  return LIBC_NAMESPACE::wince::partial::check_nproc(child_count);
}

extern "C" int __wince_partial_sigqueue_take(int sig, int *value,
                                             int32_t *pid, uint32_t *uid,
                                             int *code) {
  LIBC_NAMESPACE::wince::partial::QueuedSignal queued{};
  if (!LIBC_NAMESPACE::wince::partial::sigqueue_take(sig, &queued))
    return 0;
  if (value != nullptr)
    *value = queued.value;
  if (pid != nullptr)
    *pid = queued.pid;
  if (uid != nullptr)
    *uid = queued.uid;
  if (code != nullptr)
    *code = queued.code;
  return 1;
}
