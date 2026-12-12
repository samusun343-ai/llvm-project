//===-- Implementation header for acosh ---------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Double-precision acosh, composed from the existing exp/expm1/log/
// log1p/sqrt implementations.  This is a straightforward composition
// (a few ulp), added for the WinCE port whose libc-min surface
// includes the hyperbolic functions (design/libc-migration.md
// stage L2); a correctly-rounded implementation can replace it
// without changing the entrypoint.

#ifndef LLVM_LIBC_SRC___SUPPORT_MATH_ACOSH_H
#define LLVM_LIBC_SRC___SUPPORT_MATH_ACOSH_H

#include "src/__support/FPUtil/FPBits.h"
#include "src/__support/macros/config.h"
#include "src/__support/FPUtil/FEnvImpl.h"
#include "hdr/errno_macros.h"
#include "hdr/fenv_macros.h"
#include "src/__support/math/log.h"
#include "src/__support/math/log1p.h"
#include "src/__support/math/sqrt.h"

namespace LIBC_NAMESPACE_DECL {
namespace math {

LIBC_INLINE double acosh(double x) {
  using FPBits = fputil::FPBits<double>;
  FPBits xbits(x);
  if (xbits.is_nan())
    return x + x;
  if (x < 1.0) {
    fputil::set_errno_if_required(EDOM);
    fputil::raise_except_if_required(FE_INVALID);
    return FPBits::quiet_nan().get_val();
  }
  if (xbits.is_inf())
    return x;
  if (x > 0x1.0p27)
    return log(x) + 0.6931471805599453; // log(2x), error ~1/(4x^2)
  double root = sqrt(x - 1.0) * sqrt(x + 1.0);
  if (x < 2.0)
    return log1p((x - 1.0) + root);
  return log(x + root);
}
} // namespace math
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_MATH_ACOSH_H
