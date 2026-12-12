//===-- Implementation header for sinh ----------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Double-precision sinh, composed from the existing exp/expm1/log/
// log1p/sqrt implementations.  This is a straightforward composition
// (a few ulp), added for the WinCE port whose libc-min surface
// includes the hyperbolic functions (design/libc-migration.md
// stage L2); a correctly-rounded implementation can replace it
// without changing the entrypoint.

#ifndef LLVM_LIBC_SRC___SUPPORT_MATH_SINH_H
#define LLVM_LIBC_SRC___SUPPORT_MATH_SINH_H

#include "src/__support/FPUtil/FPBits.h"
#include "src/__support/macros/config.h"
#include "src/__support/math/exp.h"
#include "src/__support/math/expm1.h"

namespace LIBC_NAMESPACE_DECL {
namespace math {

LIBC_INLINE double sinh(double x) {
  using FPBits = fputil::FPBits<double>;
  FPBits xbits(x);
  bool negative = xbits.sign() == Sign::NEG;
  xbits.set_sign(Sign::POS);
  double ax = xbits.get_val();
  if (xbits.is_nan())
    return x + x;
  double result;
  if (ax > 20.0) {
    result = exp(ax - 0.6931471805599453) * (1.0 - exp(-2.0 * ax));
  } else {
    // (e^ax - e^-ax)/2 with e^ax = t+1, e^-ax = 1/(t+1); expm1
    // keeps small arguments accurate.
    double t = expm1(ax);
    result = 0.5 * (t + 1.0 - 1.0 / (t + 1.0));
  }
  return negative ? -result : result;
}
} // namespace math
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_MATH_SINH_H
