//===-- Implementation of feraiseexcept function --------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#undef LIBC_MATH_USE_SYSTEM_FENV

#include "src/fenv/feraiseexcept.h"
#if defined(__WINCE__)
#include "src/fenv/wince_fenv.h"
#else
#include "src/__support/FPUtil/FEnvImpl.h"
#endif
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, feraiseexcept, (int e)) {
  #if defined(__WINCE__)
  return wince_fenv::raise_except(e);
#else
  return fputil::raise_except(e);
#endif
}

} // namespace LIBC_NAMESPACE_DECL
