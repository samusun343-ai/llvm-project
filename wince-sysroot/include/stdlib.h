//===-- stdlib.h - WinCE bootstrap declarations ----------------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Bootstrap header for the WinCE target. This is NOT a libc: it only
// declares the handful of standard C functions that compiler-rt builtins
// (emutls, int_util) need declarations for, so the builtins can be built
// before the real libc (LLVM libc, Phase 1c) exists. The implementations
// come from the future libc; until then the smoke test provides stubs.
// Replace this whole directory with the real sysroot when it lands.
//
//===----------------------------------------------------------------------===//

#ifndef _WINCE_BOOTSTRAP_STDLIB_H
#define _WINCE_BOOTSTRAP_STDLIB_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void *malloc(size_t size);
void *calloc(size_t nmemb, size_t size);
void *realloc(void *ptr, size_t size);
void free(void *ptr);

__attribute__((noreturn)) void abort(void);
__attribute__((noreturn)) void exit(int status);
int atexit(void (*func)(void));

#ifdef __cplusplus
}
#endif

#endif // _WINCE_BOOTSTRAP_STDLIB_H
