/*===-- sys/types.h - WinCE minimal libc (Phase 2c) ---------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_SYS_TYPES_H
#define _WINCE_LIBCMIN_SYS_TYPES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef intptr_t ssize_t;
/* 64-bit file offsets: the device filesystem holds files past 2GiB
 * (the eMMC image itself is one), so off_t must not wrap at 2GiB. */
typedef long long off_t;
typedef uint32_t mode_t;
typedef uint32_t ino_t; /* matches LLVM libc ino_t (uintptr_t) */
typedef uint64_t dev_t;
typedef uint32_t nlink_t;
typedef uint32_t uid_t;
typedef uint32_t gid_t;
typedef int32_t pid_t;
typedef int32_t blksize_t;
typedef int32_t blkcnt_t; /* matches LLVM libc blkcnt_t (intptr_t) */
typedef long clock_t;
typedef int clockid_t;

#ifdef __cplusplus
}
#endif
#endif
