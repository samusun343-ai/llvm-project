//===-- WinCE POSIX extension layer interface ---------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX surface beyond the base sysroot, implemented as emulation
// over what the device has (loopback sockets, named kernel
// objects, the path layer): epoll, eventfd, inotify, timerfd,
// signalfd, POSIX semaphores, pty pairs, termios state, chroot,
// system/popen/exec, uid/gid identity, uname/rlimit/rusage,
// affinity, sigwait family, statx birthtime, and assorted small
// APIs.  Each entrypoint in src/<area>/wince/ is a thin wrapper
// over these functions; the semantics and the honest limits are
// documented in ext.cpp and design/posix.md.
//
// Everything here returns 0 / a value on success or an errno
// value; entrypoints translate to -1 + errno.  The object lives
// in wince_util but is only pulled in when an entrypoint that
// needs it is used: fd.cpp/socket.cpp reach it through weak
// hooks, so programs that use none of this import nothing extra.

#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_EXT_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_EXT_H

#include "src/__support/macros/config.h"

#include <stddef.h>
#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace ext {

// --- identity / system information --------------------------------
struct UtsName {
  char sysname[65];
  char nodename[65];
  char release[65];
  char version[65];
  char machine[65];
};
int uname_impl(UtsName *out);
int gethostname_impl(char *name, size_t len); // may use ws2 via weak hook
// UTS hostname state: posix2 mount_ns when linked, else an
// ext-local fallback; gethostname_impl/uname report it.
int sethostname_impl(const char *name, size_t len);
int32_t getuid_impl();
int32_t geteuid_impl();
int32_t getgid_impl();
int32_t getegid_impl();
int setuid_impl(int32_t uid);
int setgid_impl(int32_t gid);
int seteuid_impl(int32_t uid);
int setegid_impl(int32_t gid);
int setreuid_impl(int32_t ruid, int32_t euid);
int setregid_impl(int32_t rgid, int32_t egid);
int setresuid_impl(int32_t ruid, int32_t euid, int32_t suid);
int setresgid_impl(int32_t rgid, int32_t egid, int32_t sgid);
int getresuid_impl(int32_t *ruid, int32_t *euid, int32_t *suid);
int getresgid_impl(int32_t *rgid, int32_t *egid, int32_t *sgid);
int getgroups_impl(int size, int32_t *list);
int setgroups_impl(size_t size, const int32_t *list);
int initgroups_impl(const char *user, int32_t group);
int getlogin_r_impl(char *buf, size_t len);
const char *getlogin_impl(); // static storage, may be nullptr
int32_t gettid_impl();
int getcpu_impl(unsigned *cpu, unsigned *node);
int sched_affinity_get(int32_t pid, size_t size, unsigned char *mask);
int sched_affinity_set(int32_t pid, size_t size, const unsigned char *mask);
int sched_getcpu_impl();
unsigned long getauxval_impl(unsigned long type, int *error);
int prctl_impl(int option, unsigned long arg2, unsigned long arg3,
               unsigned long arg4, unsigned long arg5, int *error);

// rlimit: resource numbers are the Linux ones the macros publish.
struct RLimit {
  uint64_t cur;
  uint64_t max;
};
int getrlimit_impl(int resource, RLimit *out);
int setrlimit_impl(int resource, const RLimit *in);
struct RUsage {
  int64_t utime_sec, utime_usec;
  int64_t stime_sec, stime_usec;
  long maxrss, ixrss, idrss, isrss, minflt, majflt, nswap;
  long inblock, oublock, msgsnd, msgrcv, nsignals, nvcsw, nivcsw;
};
int getrusage_impl(int who, RUsage *out);
int prlimit_impl(int32_t pid, int resource, const RLimit *in,
                 RLimit *out);
int times_impl(int64_t *tms /* utime,stime,cutime,cstime ticks */);
long sysconf_ext(long name, int *error); // names sysconf() does not know

// --- sleeping / timers / signals -----------------------------------
int clock_nanosleep_impl(int clock_id, int flags, int64_t sec, int32_t nsec,
                         int64_t *remain_sec, int32_t *remain_nsec);
unsigned sleep_impl(unsigned seconds);
int usleep_impl(unsigned usec);
unsigned alarm_impl(unsigned seconds);
int setitimer_impl(int which, int64_t value_sec, int64_t value_usec,
                   int64_t interval_sec, int64_t interval_usec,
                   int64_t *old_value_sec, int64_t *old_value_usec,
                   int64_t *old_interval_sec, int64_t *old_interval_usec);
int getitimer_impl(int which, int64_t *value_sec, int64_t *value_usec,
                   int64_t *interval_sec, int64_t *interval_usec);
// sigset is the public 16-byte layout: bit (sig-1).
struct SigSet {
  unsigned long words[4];
};
int sigpending_impl(SigSet *out);
int sigwait_impl(const SigSet *set, int *sig);
int sigtimedwait_impl(const SigSet *set, int *sig, int64_t sec, int32_t nsec,
                      bool has_timeout);
int sigsuspend_impl(const SigSet *mask);
int sigaltstack_impl(const void *ss, void *old_ss);
int sigqueue_impl(int32_t pid, int sig, int value);
struct SigInfo {
  int signo;
  int code;
  int32_t pid;
  uint32_t uid;
  int value;
  int status;
};
int sigwaitinfo_impl(const SigSet *set, SigInfo *info, int64_t sec,
                     int32_t nsec, bool has_timeout);

// --- epoll -----------------------------------------------------------
int epoll_create_impl(int flags); // fd or -errno
int epoll_ctl_impl(int epfd, int op, int fd, uint32_t events, uint64_t data);
struct EpollEvent {
  uint32_t events;
  uint64_t data;
};
int epoll_wait_impl(int epfd, EpollEvent *events, int maxevents,
                    int timeout_ms, int *count);

// --- eventfd / timerfd / signalfd / inotify --------------------------
int eventfd_impl(unsigned initval, int flags);
int timerfd_create_impl(int clock_id, int flags);
int timerfd_settime_impl(int fd, int flags, int64_t value_sec,
                         int32_t value_nsec, int64_t interval_sec,
                         int32_t interval_nsec, int64_t *old_value_sec,
                         int32_t *old_value_nsec, int64_t *old_interval_sec,
                         int32_t *old_interval_nsec);
int timerfd_gettime_impl(int fd, int64_t *value_sec, int32_t *value_nsec,
                         int64_t *interval_sec, int32_t *interval_nsec);
int signalfd_impl(int fd, const SigSet *mask, int flags);
int inotify_init_impl(int flags);
int inotify_add_watch_impl(int fd, const char *path, uint32_t mask, int *wd);
int inotify_rm_watch_impl(int fd, int wd);

// --- semaphores --------------------------------------------------------
// sem_t storage is 32 bytes: [0]=handle [1]=magic [2]=count estimate.
int sem_init_impl(void *sem, int pshared, unsigned value);
int sem_destroy_impl(void *sem);
int sem_post_impl(void *sem);
int sem_wait_impl(void *sem);
int sem_trywait_impl(void *sem);
int sem_timedwait_impl(void *sem, int64_t sec, int32_t nsec);
int sem_getvalue_impl(void *sem, int *value);
void *sem_open_impl(const char *name, int oflag, unsigned mode,
                    unsigned value, int *error);
int sem_close_impl(void *sem);
int sem_unlink_impl(const char *name);

// --- pty / termios -----------------------------------------------------
int posix_openpt_impl(int flags);
int grantpt_impl(int fd);
int unlockpt_impl(int fd);
int ptsname_r_impl(int fd, char *buf, size_t len);
const char *ptsname_impl(int fd);
int openpty_impl(int *amaster, int *aslave, char *name, const void *termios,
                 const void *winsize);
int login_tty_impl(int fd);
struct TermiosState {
  uint32_t iflag, oflag, cflag, lflag;
  unsigned char line;
  unsigned char cc[32];
  uint32_t ispeed, ospeed;
};
int tcgetattr_impl(int fd, TermiosState *out);
int tcsetattr_impl(int fd, int action, const TermiosState *in);
int tcdrain_impl(int fd);
int tcflush_impl(int fd, int queue);
int tcflow_impl(int fd, int action);
int tcgetpgrp_impl(int fd, int32_t *pgrp);
int tcsetpgrp_impl(int fd, int32_t pgrp);
int ttyname_r_impl(int fd, char *buf, size_t len);
const char *ttyname_impl(int fd);
int isatty_impl(int fd);

// --- process / shell ---------------------------------------------------
int system_impl(const char *command, int *status);
int popen_impl(const char *command, const char *type, int *fd_out,
               void **run_out);
int pclose_impl(void *run, int *status);
void popen_stream_register(void *file, void *run);
void *popen_stream_take(void *file); // run or nullptr
int execve_impl(const char *path, char *const *argv, char *const *envp);
int execvp_impl(const char *file, char *const *argv, char *const *envp);
int execveat_impl(int dirfd, const char *path, char *const *argv,
                  char *const *envp, int flags);
int fexecve_impl(int fd, char *const *argv, char *const *envp);
int lockf_impl(int fd, int cmd, int64_t len);
int waitid_impl(int idtype, int32_t id, int options, int32_t *pid_out,
                int *code_out, int *status_out);
int daemon_impl(int nochdir, int noclose);

// --- filesystem extras -------------------------------------------------
int chroot_impl(const char *path);
int symlink_impl(const char *target, const char *path);
int symlinkat_impl(const char *target, int dirfd, const char *path);
int link_impl(const char *oldpath, const char *newpath);
int linkat_impl(int olddirfd, const char *oldpath, int newdirfd,
                const char *newpath, int flags);
int mkfifo_at_impl(int dirfd, const char *path, uint32_t mode);
int mknod_at_impl(int dirfd, const char *path, uint32_t mode, uint64_t dev);
struct StatxResult {
  uint32_t mask;
  uint32_t blksize;
  uint64_t attributes;
  uint32_t nlink, uid, gid;
  uint16_t mode;
  uint64_t ino, size, blocks, attributes_mask;
  int64_t atime_sec, btime_sec, ctime_sec, mtime_sec;
  int32_t atime_nsec, btime_nsec, ctime_nsec, mtime_nsec;
  uint32_t rdev_major, rdev_minor, dev_major, dev_minor;
};
int statx_impl(int dirfd, const char *path, int flags, unsigned mask,
               StatxResult *out);
int copy_file_range_impl(int in_fd, int64_t *in_off, int out_fd,
                         int64_t *out_off, size_t len, unsigned flags,
                         size_t *done);
int sendfile_impl(int out_fd, int in_fd, int64_t *offset, size_t count,
                  size_t *done);
int splice_impl(int fd_in, int64_t *off_in, int fd_out, int64_t *off_out,
                size_t len, unsigned flags, size_t *done);
int tee_impl(int fd_in, int fd_out, size_t len, unsigned flags, size_t *done);
int fallocate_impl(int fd, int mode, int64_t offset, int64_t len);
int syncfs_impl(int fd);
void sync_impl();
int posix_fadvise_impl(int fd, int64_t offset, int64_t len, int advice);
int posix_fallocate_impl(int fd, int64_t offset, int64_t len);
int mincore_impl(void *addr, size_t length, unsigned char *vec);
int mlock_impl(const void *addr, size_t len);
int mlock2_impl(const void *addr, size_t len, unsigned flags);
int munlock_impl(const void *addr, size_t len);
int mlockall_impl(int flags);
int munlockall_impl();
int shm_open_impl(const char *name, int oflag, uint32_t mode);
int shm_unlink_impl(const char *name);
int memfd_create_impl(const char *name, unsigned flags);
int clearenv_impl();
int scandir_impl(const char *path,
                 int (*filter)(const void *),
                 int (*compar)(const void *, const void *), void ***list_out,
                 int *count_out);
int readlinkat_impl(int dirfd, const char *path, char *buf, size_t len,
                    size_t *done);
int fchownat_impl(int dirfd, const char *path, int32_t uid, int32_t gid,
                  int flags);
int chown_impl(const char *path, int32_t uid, int32_t gid);
int fchown_impl(int fd, int32_t uid, int32_t gid);
int lchown_impl(const char *path, int32_t uid, int32_t gid);
int faccessat2_impl(int dirfd, const char *path, int mode, int flags);

// --- memory ------------------------------------------------------------
void *memalign_impl(size_t alignment, size_t size);
void *valloc_impl(size_t size);
void *pvalloc_impl(size_t size);
int posix_memalign_impl(void **out, size_t alignment, size_t size);
void arc4random_buf_impl(void *buf, size_t len);
uint32_t arc4random_impl();
uint32_t arc4random_uniform_impl(uint32_t upper);

// --- network extras ------------------------------------------------------
struct IfAddr {
  char name[16];
  uint32_t flags;
  uint32_t addr;    // network byte order IPv4
  uint32_t netmask; // network byte order
  uint32_t broadaddr;
};
int getifaddrs_impl(IfAddr **out, int *count);
void freeifaddrs_impl(IfAddr *list);
unsigned if_nametoindex_impl(const char *name);
char *if_indextoname_impl(unsigned index, char *buf);
struct IfNameIndex {
  unsigned index;
  char name[16];
};
int if_nameindex_impl(IfNameIndex **out, int *count);
void if_freenameindex_impl(IfNameIndex *list);

} // namespace ext
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_EXT_H
