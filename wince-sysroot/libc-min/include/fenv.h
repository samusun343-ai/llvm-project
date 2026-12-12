/*===-- fenv.h - WinCE minimal libc (Phase 3a) --------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * ARM926EJ-S has no FPU: all floating point is compiler-rt soft-float,
 * which always rounds to nearest and does not maintain exception
 * flags.  This header therefore reports exactly that environment
 * instead of pretending to offer directed rounding: fesetround()
 * accepts only FE_TONEAREST, flag queries always read zero, and
 * feraiseexcept() is a no-op.  Code that requires directed rounding
 * will fail loudly at fesetround() rather than compute wrongly.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_FENV_H
#define _WINCE_LIBCMIN_FENV_H

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned int fexcept_t;
typedef struct {
  unsigned int __control;
  unsigned int __status;
} fenv_t;

#define FE_INVALID 0x01
#define FE_DIVBYZERO 0x02
#define FE_OVERFLOW 0x04
#define FE_UNDERFLOW 0x08
#define FE_INEXACT 0x10
#define FE_ALL_EXCEPT                                                          \
  (FE_INVALID | FE_DIVBYZERO | FE_OVERFLOW | FE_UNDERFLOW | FE_INEXACT)

#define FE_TONEAREST 0
#define FE_DOWNWARD 1
#define FE_UPWARD 2
#define FE_TOWARDZERO 3

extern const fenv_t __wince_fe_dfl_env;
#define FE_DFL_ENV (&__wince_fe_dfl_env)

int fegetround(void);
int fesetround(int mode);
int feclearexcept(int excepts);
int fegetexceptflag(fexcept_t *flagp, int excepts);
int feraiseexcept(int excepts);
int fesetexceptflag(const fexcept_t *flagp, int excepts);
int fetestexcept(int excepts);
int fegetenv(fenv_t *envp);
int feholdexcept(fenv_t *envp);
int fesetenv(const fenv_t *envp);
int feupdateenv(const fenv_t *envp);

#ifdef __cplusplus
}
#endif
#endif
