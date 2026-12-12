/*===-- fcntl.h - WinCE minimal libc (Phase 1b) -------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_FCNTL_H
#define _WINCE_LIBCMIN_FCNTL_H

#include <sys/types.h> /* off_t, pid_t for struct flock */

#ifdef __cplusplus
extern "C" {
#endif

#define O_RDONLY 0x0000
#define O_WRONLY 0x0001
#define O_RDWR 0x0002
#define O_ACCMODE 0x0003
#define O_CREAT 0x0040
#define O_EXCL 0x0080
#define O_TRUNC 0x0200
#define O_APPEND 0x0400
#define O_BINARY 0x8000 /* accepted, no-op: everything is binary */
#define O_TEXT 0x4000   /* accepted, no-op */
/* Phase 2c: O_DIRECTORY opens a directory fd (path-backed, no OS
 * handle; read/write fail with EISDIR).  O_CLOEXEC/O_NONBLOCK are
 * accepted and recorded but have no observable effect yet (no exec,
 * no blocking-mode distinction on regular files).  O_NOFOLLOW is a
 * no-op: there are no symlinks. */
#define O_NONBLOCK 0x0800
#define O_DIRECTORY 0x10000
#define O_NOFOLLOW 0x20000
#define O_CLOEXEC 0x80000

#define AT_FDCWD (-100)
#define AT_SYMLINK_NOFOLLOW 0x100
#define AT_REMOVEDIR 0x200
#define AT_SYMLINK_FOLLOW 0x400
#define AT_EACCESS 0x200

int open(const char *path, int flags, ...);
int openat(int dirfd, const char *path, int flags, ...);
int creat(const char *path, int mode);

/* Phase 2c socket layer: fcntl() over the fd table (src/file.c).
 * F_GETFL/F_SETFL carry O_NONBLOCK (real on sockets via ws2
 * ioctlsocket FIONBIO, recorded-only on files), F_DUPFD duplicates,
 * F_GETFD/F_SETFD accept FD_CLOEXEC as a no-op (no exec). */
#define F_DUPFD 0
#define F_GETFD 1
#define F_SETFD 2
#define F_GETFL 3
#define F_SETFL 4
#define F_DUPFD_CLOEXEC 1030
#define FD_CLOEXEC 1
/* POSIX record locks (src/file.c).  Locks are recorded in a
 * process-local table with POSIX self-semantics (a process never
 * conflicts with itself, F_GETLK therefore reports F_UNLCK, and
 * closing an fd for the file drops the process's locks on it).
 * Cross-process exclusion is NOT provided: the device LockFileEx
 * entry point exists but its semantics are unmeasured, so it is
 * not called yet.  F_SETLKW never blocks for the same reason. */
#define F_RDLCK 0
#define F_WRLCK 1
#define F_UNLCK 2
#define F_GETLK 5
#define F_SETLK 6
#define F_SETLKW 7
struct flock {
  short l_type;
  short l_whence;
  off_t l_start;
  off_t l_len;
  pid_t l_pid;
};
int fcntl(int fd, int cmd, ...);

#ifdef __cplusplus
}
#endif
#endif
