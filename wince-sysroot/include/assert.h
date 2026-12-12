//===-- assert.h - WinCE bootstrap declarations ----------------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Bootstrap header (see stdlib.h in this directory).
//
//===----------------------------------------------------------------------===//

#ifndef _WINCE_BOOTSTRAP_ASSERT_H
#define _WINCE_BOOTSTRAP_ASSERT_H

#ifdef NDEBUG
#define assert(expr) ((void)0)
#else
#ifdef __cplusplus
extern "C" {
#endif
__attribute__((noreturn)) void abort(void);
#ifdef __cplusplus
}
#endif
#define assert(expr) ((expr) ? (void)0 : abort())
#endif

#endif // _WINCE_BOOTSTRAP_ASSERT_H
