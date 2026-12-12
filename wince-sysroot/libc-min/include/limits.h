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

#if defined(__has_include_next)
# if __has_include_next(<limits.h>)
#  include_next <limits.h>
# endif
#endif
/* In the packaged sysroot this header sits after the compiler
 * resource directory, so include_next finds nothing; provide the
 * core C limits from the compiler's builtin macros then. */
#ifndef CHAR_BIT
#define CHAR_BIT __CHAR_BIT__
#define SCHAR_MIN (-__SCHAR_MAX__ - 1)
#define SCHAR_MAX __SCHAR_MAX__
#define UCHAR_MAX (__SCHAR_MAX__ * 2 + 1)
#define CHAR_MIN SCHAR_MIN
#define CHAR_MAX SCHAR_MAX
#define SHRT_MIN (-__SHRT_MAX__ - 1)
#define SHRT_MAX __SHRT_MAX__
#define USHRT_MAX (__SHRT_MAX__ * 2 + 1)
#define INT_MIN (-__INT_MAX__ - 1)
#define INT_MAX __INT_MAX__
#define UINT_MAX (__INT_MAX__ * 2U + 1U)
#define LONG_MIN (-__LONG_MAX__ - 1L)
#define LONG_MAX __LONG_MAX__
#define ULONG_MAX (__LONG_MAX__ * 2UL + 1UL)
#define LLONG_MIN (-__LONG_LONG_MAX__ - 1LL)
#define LLONG_MAX __LONG_LONG_MAX__
#define ULLONG_MAX (__LONG_LONG_MAX__ * 2ULL + 1ULL)
#define MB_LEN_MAX 4
#endif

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
#define OPEN_MAX 1024 /* == fd table size (src/file.c MAX_FDS) */
#endif
#ifndef IOV_MAX
#define IOV_MAX 1024 /* readv/writev/preadv/pwritev cap (src/file.c) */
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
