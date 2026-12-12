//===-- WinCE soft-float floating point environment --------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L6 judgment (design/libc-migration.md): ARM926EJ-S has no
// FPU, so all floating point is compiler-rt soft-float, which
// always rounds to nearest and does not maintain exception flags.
// The generic ARM FEnvImpl drives the VFP FPSCR
// (__builtin_arm_get_fpscr, flds/fdivs in raise_except), which
// would fault on this device, so WinCE does not use it.  Instead
// this reports exactly the environment that exists, as libc-min
// did: fesetround accepts only FE_TONEAREST (anything else fails
// visibly rather than computing wrongly), flag queries always
// read zero, feraiseexcept is a no-op.  FE_* values and fenv_t
// are the generated header's (FE_DFL_ENV == (fenv_t *)-1,
// fenv_t is one unsigned word), which differ from libc-min's.

#ifndef LLVM_LIBC_SRC_FENV_WINCE_FENV_H
#define LLVM_LIBC_SRC_FENV_WINCE_FENV_H

#include "hdr/fenv_macros.h"
#include "hdr/types/fenv_t.h"
#include "src/__support/macros/attributes.h" // LIBC_INLINE
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince_fenv {

LIBC_INLINE int get_round() { return FE_TONEAREST; }

LIBC_INLINE int set_round(int mode) {
  return mode == FE_TONEAREST ? 0 : -1;
}

LIBC_INLINE int clear_except(int) { return 0; }
LIBC_INLINE int test_except(int) { return 0; }
LIBC_INLINE int raise_except(int) { return 0; }
LIBC_INLINE int set_except(int) { return 0; }
LIBC_INLINE int disable_except(int) { return 0; }

LIBC_INLINE int get_env(fenv_t *envp) {
  if (!envp)
    return -1;
  envp->__fpscr = 0; // round-to-nearest, no flags, nothing enabled
  return 0;
}

LIBC_INLINE int set_env(const fenv_t *envp) {
  if (envp == FE_DFL_ENV)
    return 0;
  if (!envp)
    return -1;
  return envp->__fpscr == 0 ? 0 : -1;
}

} // namespace wince_fenv
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_FENV_WINCE_FENV_H
