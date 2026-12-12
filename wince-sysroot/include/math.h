//===-- math.h - WinCE bootstrap declarations ------------------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Bootstrap header (see stdlib.h in this directory): only what
// compiler-rt builtins reference.
//
//===----------------------------------------------------------------------===//

#ifndef _WINCE_BOOTSTRAP_MATH_H
#define _WINCE_BOOTSTRAP_MATH_H

#ifdef __cplusplus
extern "C" {
#endif

double fabs(double x);
float fabsf(float x);
double sqrt(double x);
float sqrtf(float x);

#ifdef __cplusplus
}
#endif

#endif // _WINCE_BOOTSTRAP_MATH_H
