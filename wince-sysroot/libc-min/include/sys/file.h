/*===-- sys/file.h - WinCE minimal libc ---------------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * BSD flock() over a process-local table (src/file.c): locks are
 * associated with the open file description (dup shares it), a
 * conflicting LOCK_EX/LOCK_SH from another description in this
 * process fails with EWOULDBLOCK under LOCK_NB and blocks
 * (polling) otherwise, and closing the last fd of the description
 * releases it.  Cross-process exclusion is not provided (see the
 * record-lock note in <fcntl.h>).
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_SYS_FILE_H
#define _WINCE_LIBCMIN_SYS_FILE_H

#ifdef __cplusplus
extern "C" {
#endif

#define LOCK_SH 1
#define LOCK_EX 2
#define LOCK_UN 8
#define LOCK_NB 4

int flock(int fd, int operation);

#ifdef __cplusplus
}
#endif
#endif
