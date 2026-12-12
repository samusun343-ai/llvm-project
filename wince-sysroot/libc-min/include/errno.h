/*===-- errno.h - WinCE minimal libc (Phase 1b) -------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_ERRNO_H
#define _WINCE_LIBCMIN_ERRNO_H

#ifdef __cplusplus
extern "C" {
#endif

/* Phase 2b: errno is a thread_local cell (src/errno.c), which the
 * WinCE target lowers to emutls.  Threads created with
 * pthread_create register their stack range with emutls, so each
 * gets its own errno; the main thread uses its registered range (or
 * the default context) and unregistered CreateThread threads share
 * the default context.  See design/pthread.md. */
int *__errno_location(void);
#define errno (*__errno_location())

#define EPERM 1
#define ENOENT 2
#define ESRCH 3
#define EINTR 4
#define EIO 5
#define ENXIO 6
#define E2BIG 7
#define ENOEXEC 8
#define EBADF 9
#define ECHILD 10
#define EAGAIN 11
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EBUSY 16
#define EEXIST 17
#define EXDEV 18
#define ENODEV 19
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22
#define ENFILE 23
#define EMFILE 24
#define ENOTTY 25
#define EFBIG 27
#define ENOSPC 28
#define ESPIPE 29
#define EROFS 30
#define EMLINK 31
#define EPIPE 32
#define EDOM 33
#define ERANGE 34
#define ENAMETOOLONG 36
#define ENOSYS 38
#define ENOTEMPTY 39
#define ELOOP 40
#define EDEADLK 35
#define EOVERFLOW 75
#define EILSEQ 84
#define ENOTSUP 95
#define EOPNOTSUPP 95
#define ETIMEDOUT 110
#define ECANCELED 125

#ifdef __cplusplus
}
#endif
#endif
