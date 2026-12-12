//===-- Implementation header for cosh ----------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Double-precision cosh, composed from the existing exp/expm1/log/
// log1p/sqrt implementations.  This is a straightforward composition
// (a few ulp), added for the WinCE port whose libc-min surface
// includes the hyperbolic functions (design/libc-migration.md
// stage L2); a correctly-rounded implementation can replace it
// without changing the entrypoint.

#ifndef LLVM_LIBC_SRC___SUPPORT_MATH_COSH_H
#define LLVM_LIBC_SRC___SUPPORT_MATH_COSH_H

#include "src/__support/FPUtil/FPBits.h"
#include "src/__support/macros/config.h"
#include "src/__support/math/exp.h"

namespace LIBC_NAMESPACE_DECL {
namespace math {

LIBC_INLINE double cosh(double x) {
  using FPBits = fputil::FPBits<double>;
  FPBits xbits(x);
  xbits.set_sign(Sign::POS);
  double ax = xbits.get_val();
  if (xbits.is_nan())
    return x + x;
  if (ax > 20.0) {
    // exp(ax) alone would overflow before cosh does; factor out
    // the 1/2 as exp(-ln2).  Overflow (ax > ln(2*DBL_MAX)) then
    // comes from exp itself, with its ERANGE/FE_OVERFLOW.
    return exp(ax - 0.6931471805599453) * (1.0 + exp(-2.0 * ax));
  }
  double t = exp(ax);
  return 0.5 * (t + 1.0 / t);
}
} // namespace math
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_MATH_COSH_H
