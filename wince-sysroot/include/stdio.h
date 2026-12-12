//===-- stdio.h - WinCE bootstrap declarations -----------------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Bootstrap header for the WinCE target; see stdlib.h in this directory
// for why this exists. Only what compiler-rt's eprintf.c needs.
// Declarations only, implementations come from the future libc.
//
//===----------------------------------------------------------------------===//

#ifndef _WINCE_BOOTSTRAP_STDIO_H
#define _WINCE_BOOTSTRAP_STDIO_H

#include <stdarg.h>
#include <stddef.h>

/* FILE stays outside extern "C": libc++'s <cstdio>/<cwchar> both do
 * using ::FILE, which conflicts for a C-linkage typedef. */
typedef struct _WINCE_FILE FILE;

#ifdef __cplusplus
extern "C" {
#endif

extern FILE *stdin;
extern FILE *stdout;
extern FILE *stderr;

int fprintf(FILE *__restrict__ stream, const char *__restrict__ format, ...);
int vfprintf(FILE *__restrict__ stream, const char *__restrict__ format, va_list ap);
int fflush(FILE *stream);

#ifdef __cplusplus
}
#endif

#endif // _WINCE_BOOTSTRAP_STDIO_H
