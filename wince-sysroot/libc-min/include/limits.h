/*===-- limits.h - WinCE minimal libc ------------------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*/
/* The compiler's own <limits.h> (clang resource header) provides the
 * C limits for the target; this wrapper adds the POSIX limits that
 * libc-min's types imply.  The guard is deliberately not _LIMITS_H:
 * the resource header uses that name and must not be skipped. */
#ifndef _WINCE_LIBCMIN_LIMITS_H
#define _WINCE_LIBCMIN_LIMITS_H

#include_next <limits.h>

/* ssize_t is intptr_t (sys/types.h), 32-bit on this target. */
#ifndef SSIZE_MAX
#define SSIZE_MAX 2147483647L
#endif

/* POSIX minimums / values matching libc-min's implementation:
 * PATH_MAX agrees with unistd.h, OPEN_MAX with the fd table size
 * reported by sysconf(_SC_OPEN_MAX) (src/posix.c). */
#ifndef PATH_MAX
#define PATH_MAX 1024
#endif
#ifndef OPEN_MAX
#define OPEN_MAX 64
#endif
#ifndef NAME_MAX
#define NAME_MAX 255
#endif
#ifndef _POSIX_PATH_MAX
#define _POSIX_PATH_MAX 256
#endif
#ifndef _POSIX_NAME_MAX
#define _POSIX_NAME_MAX 14
#endif
#ifndef _POSIX_OPEN_MAX
#define _POSIX_OPEN_MAX 20
#endif
#ifndef ARG_MAX
#define ARG_MAX 131072
#endif
#ifndef HOST_NAME_MAX
#define HOST_NAME_MAX 255
#endif
#ifndef LOGIN_NAME_MAX
#define LOGIN_NAME_MAX 256
#endif
#ifndef TTY_NAME_MAX
#define TTY_NAME_MAX 32
#endif
#ifndef PTHREAD_KEYS_MAX
#define PTHREAD_KEYS_MAX 128
#endif
/* PTHREAD_STACK_MIN lives in pthread.h. */
#ifndef SEM_VALUE_MAX
#define SEM_VALUE_MAX 32767
#endif
#ifndef NZERO
#define NZERO 20
#endif

#endif /* _WINCE_LIBCMIN_LIMITS_H */
