/*===-- direct.h - WinCE minimal libc (MSVC-compat surface) -------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * MSVC-style directory functions over the POSIX layer.  WinCE has
 * no drive letters and no real current directory (the fd layer
 * emulates one, src/file.c): _getdrive() returns 0 and _chdrive()
 * always fails with EINVAL instead of inventing a C: drive.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_DIRECT_H
#define _WINCE_LIBCMIN_DIRECT_H

#ifdef __cplusplus
extern "C" {
#endif

int _mkdir(const char *path);
int _rmdir(const char *path);
char *_getcwd(char *buf, int maxlen);
int _chdir(const char *path);
int _getdrive(void);
int _chdrive(int drive);

#ifdef __cplusplus
}
#endif
#endif
