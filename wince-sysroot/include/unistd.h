//===-- unistd.h - WinCE bootstrap declarations ----------------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Bootstrap header (see stdlib.h in this directory).
//
//===----------------------------------------------------------------------===//

#ifndef _WINCE_BOOTSTRAP_UNISTD_H
#define _WINCE_BOOTSTRAP_UNISTD_H

#include <stddef.h>

typedef int ssize_t;

#ifdef __cplusplus
extern "C" {
#endif
ssize_t read(int fd, void *buf, size_t count);
ssize_t write(int fd, const void *buf, size_t count);
int close(int fd);
#ifdef __cplusplus
}
#endif

#endif // _WINCE_BOOTSTRAP_UNISTD_H
