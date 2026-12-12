//===-- string.h - WinCE bootstrap declarations ----------------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Bootstrap header for the WinCE target; see stdlib.h in this directory
// for why this exists. Declarations only, implementations come from the
// future libc.
//
//===----------------------------------------------------------------------===//

#ifndef _WINCE_BOOTSTRAP_STRING_H
#define _WINCE_BOOTSTRAP_STRING_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void *memcpy(void *__restrict__ dest, const void *__restrict__ src, size_t n);
void *memmove(void *dest, const void *src, size_t n);
void *memset(void *s, int c, size_t n);
int memcmp(const void *s1, const void *s2, size_t n);
size_t strlen(const char *s);

#ifdef __cplusplus
}
#endif

#endif // _WINCE_BOOTSTRAP_STRING_H
