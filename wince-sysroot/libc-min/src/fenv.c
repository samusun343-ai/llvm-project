/*===-- fenv.c - WinCE minimal libc (Phase 3a) --------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Soft-float environment: round-to-nearest always, no exception
 * flags.  See fenv.h for why this is reported honestly.
 *
 *===----------------------------------------------------------------------===*/
#include <fenv.h>
#include <stddef.h>

const fenv_t __wince_fe_dfl_env = {FE_TONEAREST, 0};

int fegetround(void) { return FE_TONEAREST; }
int fesetround(int mode) { return mode == FE_TONEAREST ? 0 : -1; }
int feclearexcept(int excepts) {
  (void)excepts;
  return 0;
}
int fegetexceptflag(fexcept_t *flagp, int excepts) {
  (void)excepts;
  if (flagp)
    *flagp = 0;
  return 0;
}
int feraiseexcept(int excepts) {
  (void)excepts;
  return 0;
}
int fesetexceptflag(const fexcept_t *flagp, int excepts) {
  (void)flagp;
  (void)excepts;
  return 0;
}
int fetestexcept(int excepts) {
  (void)excepts;
  return 0;
}
int fegetenv(fenv_t *envp) {
  if (!envp)
    return -1;
  *envp = __wince_fe_dfl_env;
  return 0;
}
int feholdexcept(fenv_t *envp) { return fegetenv(envp); }
int fesetenv(const fenv_t *envp) {
  if (!envp)
    return -1;
  return envp->__control == FE_TONEAREST ? 0 : -1;
}
int feupdateenv(const fenv_t *envp) { return fesetenv(envp); }
