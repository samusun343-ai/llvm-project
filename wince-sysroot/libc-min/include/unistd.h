/*===-- unistd.h - WinCE minimal libc (Phase 1b) ------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_UNISTD_H
#define _WINCE_LIBCMIN_UNISTD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include <sys/types.h> /* ssize_t, off_t (64-bit), mode_t, pid_t */

/* POSIX feature macros for what libc-min actually implements
 * (clock_gettime/timespec_get in src/time.c).  libc++'s chrono
 * selects its clock_gettime path from _POSIX_TIMERS. */
#define _POSIX_VERSION 200809L
#define _POSIX_TIMERS 200809L
#define _POSIX_MONOTONIC_CLOCK 200809L

#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define F_OK 0
#define R_OK 4
#define W_OK 2
#define X_OK 1

ssize_t read(int fd, void *buf, size_t count);
ssize_t write(int fd, const void *buf, size_t count);
/* Positioned I/O (src/file.c): regular files only, ESPIPE on
 * sockets/debug output, EISDIR on directories.  Implemented as
 * save-offset/seek/transfer/restore, so not atomic against another
 * thread moving the same description's offset.  O_APPEND pwrite
 * appends regardless of offset. */
ssize_t pread(int fd, void *buf, size_t count, off_t offset);
ssize_t pwrite(int fd, const void *buf, size_t count, off_t offset);
int close(int fd);
off_t lseek(int fd, off_t offset, int whence);
int unlink(const char *path);
int access(const char *path, int mode);
char *getcwd(char *buf, size_t size);
int chdir(const char *path);
int isatty(int fd);
/* POSIX _exit (same as _Exit) and pause (sleeps forever: no
 * asynchronous signal delivery exists to wake it; see signal.h). */
__attribute__((noreturn)) void _exit(int status);
int pause(void);

/* Phase 2c POSIX layer (src/posix.c, src/file.c).  Paths are UTF-8
 * with '/' separators; getcwd returns the '/'-separated form. */
#define PATH_MAX 1024
#define _PC_PATH_MAX 0
#define _PC_NAME_MAX 1
#define _SC_PAGESIZE 0
#define _SC_OPEN_MAX 1
#define _SC_CLK_TCK 2
#define _SC_IOV_MAX 3
int rmdir(const char *path);
int truncate(const char *path, off_t length);
int ftruncate(int fd, off_t length);
int fsync(int fd);
int fdatasync(int fd);
int link(const char *oldpath, const char *newpath);
int symlink(const char *target, const char *linkpath);
ssize_t readlink(const char *path, char *buf, size_t bufsiz);
char *realpath(const char *path, char *resolved_path);
long pathconf(const char *path, int name);
long fpathconf(int fd, int name);
long sysconf(int name);
int getpagesize(void);
int getdtablesize(void); /* == OPEN_MAX (fd table size) */
pid_t getpid(void);
/* No owners on WinCE: uid/gid are always 0, and chown to 0/-1
 * succeeds as a no-op (anything else is EPERM).  src/posix.c. */
uid_t getuid(void);
uid_t geteuid(void);
gid_t getgid(void);
gid_t getegid(void);
int chown(const char *path, uid_t owner, gid_t group);
int fchown(int fd, uid_t owner, gid_t group);
int lchown(const char *path, uid_t owner, gid_t group);
int faccessat(int dirfd, const char *path, int mode, int flags);
int unlinkat(int dirfd, const char *path, int flags);
int renameat(int olddirfd, const char *oldpath, int newdirfd,
             const char *newpath);

/* Phase 2c socket layer: dup/dup2 share the underlying file/socket
 * (fd-table refcount, src/file.c); pipe() is a loopback socketpair
 * (src/socket.c, so using it pulls in ws2); gethostname() is ws2
 * gethostname @55 (src/socket.c). */
int dup(int oldfd);
int dup2(int oldfd, int newfd);
int pipe(int pipefd[2]);
int gethostname(char *name, size_t len);

#ifdef __cplusplus
}
#endif
#endif
