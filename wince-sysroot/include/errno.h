//===-- errno.h - WinCE bootstrap declarations -----------------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Bootstrap header (see stdlib.h in this directory). Values follow the
// usual POSIX numbering used by the minimal libc in ../libc-min.
//
//===----------------------------------------------------------------------===//

#ifndef _WINCE_BOOTSTRAP_ERRNO_H
#define _WINCE_BOOTSTRAP_ERRNO_H

#ifdef __cplusplus
extern "C" {
#endif
extern int errno;
#ifdef __cplusplus
}
#endif

#define EPERM 1
#define ENOENT 2
#define EIO 5
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EEXIST 17
#define ENODEV 19
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22
#define ENFILE 23
#define EMFILE 24
#define EFBIG 27
#define ENOSPC 28
#define ESPIPE 29
#define EROFS 30
#define ERANGE 34
#define ENAMETOOLONG 36
#define ENOSYS 38
#define ENOTEMPTY 39
#define EOVERFLOW 75

#endif // _WINCE_BOOTSTRAP_ERRNO_H
