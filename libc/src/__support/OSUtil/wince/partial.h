//===-- WinCE POSIX Partial-gap closure layer -------------------*- C++ -*-===//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//
// State and operations that close the former Partial items without
// growing ext.cpp further: virtual identity, enforced rlimits,
// measured rusage counters, affinity, auxv/prctl, fallocate/fadvise,
// mlock registry, interface enumeration, exec/daemon helpers and
// queued signal values.  Classification per API is in partial.cpp
// and PARTIAL.md next to this file.  All functions return 0/value or
// an errno value unless noted; they do not set libc_errno.
#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_PARTIAL_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_PARTIAL_H
#include "src/__support/OSUtil/wince/ext.h"
#include "src/__support/macros/config.h"
#include <stddef.h>
#include <stdint.h>
namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace partial {
// Virtual identity (Emulated): one device user, but the full
// r/e/s uid/gid + supplementary-group state machine is kept,
// inherited through the spawn descriptor, and reflected in
// SCM_CREDENTIALS, stat ownership and AT_UID/...  It is not a
// kernel credential and foreign processes cannot see it.
struct Identity {
  int32_t ruid, euid, suid, rgid, egid, sgid;
  int32_t groups[32];
  uint32_t ngroups;
};
Identity identity_snapshot();
void identity_install(const Identity &id); // spawn descriptor
int32_t getuid(); int32_t geteuid(); int32_t getgid(); int32_t getegid();
int setuid(int32_t); int setgid(int32_t);
int seteuid(int32_t); int setegid(int32_t);
int setreuid(int32_t, int32_t); int setregid(int32_t, int32_t);
int setresuid(int32_t, int32_t, int32_t);
int setresgid(int32_t, int32_t, int32_t);
int getresuid(int32_t *, int32_t *, int32_t *);
int getresgid(int32_t *, int32_t *, int32_t *);
int getgroups(int, int32_t *);
int setgroups(size_t, const int32_t *);
int initgroups(const char *, int32_t);
bool identity_privileged(); // euid==0 in the virtual model
// Ownership recorded for files created/changed through this layer
// is not stored on the FAT volume; stat reports the caller's
// virtual ids (see PARTIAL.md).  chown validates against identity.
int chown_check(int32_t uid, int32_t gid);

// rlimits (Emulated, enforced where this layer is the gate):
// NOFILE at fd allocation (weak hook from fd.cpp), NPROC at spawn,
// FSIZE at write/truncate (SIGXFSZ + EFBIG), CPU/AS/DATA/STACK/
// MEMLOCK/LOCKS/SIGPENDING/MSGQUEUE/NICE/RTPRIO/RTTIME recorded,
// inherited, and checked at the operations named in partial.cpp.
int getrlimit(int resource, ext::RLimit *out);
int setrlimit(int resource, const ext::RLimit *in);
int prlimit(int32_t pid, int resource, const ext::RLimit *in,
            ext::RLimit *out);
uint64_t rlimit_cur(int resource); // ~0 = infinity
void rlimits_snapshot(ext::RLimit out[16]);
void rlimits_install(const ext::RLimit in[16]);
int check_fsize(int64_t end_offset); // 0 or EFBIG (raises SIGXFSZ)
int check_nofile(int open_count);
int check_nproc(int child_count);

// rusage (Emulated/measured): wall-clock since process start is
// split by sampled busy fraction, I/O block counts come from fd
// read/write hooks, maxrss is the sampled committed heap+stack
// high-water mark, children accumulate reaped-child lifetimes.
int getrusage(int who, ext::RUsage *out);
int times(int64_t tms[4]);
void note_io(size_t bytes, bool write);
void note_child(int64_t elapsed_ns, int status);
void note_signal();
void note_context_switch(bool voluntary);

// affinity/gettid (Emulated on the single core): the mask is
// stored per process, inherited, and validated; cpu 0 is the only
// runnable cpu, so a mask excluding it is EINVAL.  gettid is a
// stable per-thread synthetic id (descriptor-derived, never 0).
int affinity_get(int32_t pid, size_t size, unsigned char *mask);
int affinity_set(int32_t pid, size_t size, const unsigned char *mask);
uint32_t affinity_mask();
void affinity_install(uint32_t mask);
int32_t gettid();

// auxv/prctl (Emulated): AT_RANDOM points at 16 CSPRNG bytes
// generated once per process (stable address, as Linux requires);
// prctl keeps name/dumpable/keepcaps/no_new_privs/seccomp state,
// thread name, and timer slack; unknown options are EINVAL.
unsigned long getauxval(unsigned long type, int *error);
int prctl(int option, unsigned long a2, unsigned long a3,
          unsigned long a4, unsigned long a5, int *error);
const char *prctl_name();
void prctl_install(const char *name, int dumpable, int no_new_privs);

// fallocate/fadvise (Emulated over truncate/zero-fill): all Linux
// modes; see partial.cpp for the exact per-mode contract.
int fallocate(int fd, int mode, int64_t offset, int64_t len);
int posix_fadvise(int fd, int64_t offset, int64_t len, int advice);
int posix_fallocate(int fd, int64_t offset, int64_t len);

// mlock (Conditional): ranges are registered, touched, and a
// watchdog thread re-touches resident pages and reports loss via
// mincore; the device has no paging file, so residency is the
// observable contract.  MLOCK_ONFAULT defers touching to first
// fault-page sampling by the watchdog.
int mlock(const void *addr, size_t len, unsigned flags);
int munlock(const void *addr, size_t len);
int mlockall(int flags);
int munlockall();
int mincore(void *addr, size_t length, unsigned char *vec);

// Interfaces (Emulated enumeration over ws2): lo plus every
// address the resolver reports for the device hostname, plus the
// getsockname address of a connected UDP socket when available.
int getifaddrs(ext::IfAddr **out, int *count);
unsigned if_nametoindex(const char *name);
char *if_indextoname(unsigned index, char *buf);
struct IfNameIndex { unsigned index; char name[16]; };
int if_nameindex(IfNameIndex **out, int *count);
void if_freenameindex(IfNameIndex *list);

// exec family (Emulated): spawn + wait + exit, but every
// inheritable fd (not just stdio) crosses through the descriptor,
// O_CLOEXEC fds are closed, and the child keeps this process's
// virtual pid/ppid/pgid/sid/identity/rlimits.  The native process
// is new; that is the stated limit.
int execve(const char *path, char *const *argv, char *const *envp,
           bool search_path);
int execveat(int dirfd, const char *path, char *const *argv,
             char *const *envp, int flags);
int fexecve(int fd, char *const *argv, char *const *envp);
// daemon (Emulated, spawn-helper): re-executes this program as a
// detached helper in a new session; the helper's daemon() call
// returns 0 and execution continues there.  Call daemon() before
// doing work that must not run twice (see PARTIAL.md).
int daemon(int nochdir, int noclose);
bool daemon_helper_active();

// readlinkat (Native for marker symlinks, Emulated /proc):
// AT_EMPTY_PATH, /proc/self/exe, /proc/self/fd/N, /proc/self/cwd.
int readlinkat(int dirfd, const char *path, char *buf, size_t len,
               size_t *done);

// Queued signals (Emulated): sigqueue values are queued per
// signal and delivered to sigwaitinfo/sigtimedwait/SA_SIGINFO.
struct QueuedSignal { int sig; int value; int32_t pid; uint32_t uid; int code; };
int sigqueue(int32_t pid, int sig, int value);
bool sigqueue_take(int sig, QueuedSignal *out);
bool sigqueue_peek(int sig);
void sigqueue_note_child(int32_t pid, int status);
} // namespace partial
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
#endif
