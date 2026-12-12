/*===-- fcntl.h - WinCE minimal libc (Phase 1b) -------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_FCNTL_H
#define _WINCE_LIBCMIN_FCNTL_H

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

#ifdef __cplusplus
}
#endif
#endif
