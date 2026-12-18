/* wince/fork_broker.h -- WinCE POSIX completion surface (handwritten sysroot
 * extension header; upstream llvm-libc has no yaml for this).
 * fork broker [Partial/Emulated].
 * Classification and limits: see posix2.h in the OS layer and
 * CHANGES.md.  Nothing here returns ENOSYS as a final state. */
#ifndef WINCE_EXT_WINCE_FORK_BROKER_H
#define WINCE_EXT_WINCE_FORK_BROKER_H
#ifdef __cplusplus
extern "C" {
#endif

/* fork()/vfork() broker-child driving (posix2_fork.cpp).  fork
 * returns a real child pid with inherited cwd/env/fds; the child
 * does not resume at the fork return with a copy of memory.
 * These calls drive the broker child: exec replaces its image
 * (the fork+exec idiom), exit/chdir/dup2/close adjust it before
 * exec.  Arguments containing newlines cannot cross. */
int wince_fork_broker_exec(int pid, const char *path,
                           char *const *argv, char *const *envp);
int wince_fork_broker_exit(int pid, int code);
int wince_fork_broker_chdir(int pid, const char *path);
int wince_fork_broker_dup2(int pid, int oldfd, int newfd);
int wince_fork_broker_close(int pid, int fd);

#ifdef __cplusplus
}
#endif
#endif /* WINCE_EXT_WINCE_FORK_BROKER_H */
