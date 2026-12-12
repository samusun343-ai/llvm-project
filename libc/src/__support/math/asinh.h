//===-- Implementation header for asinh ---------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Double-precision asinh, composed from the existing exp/expm1/log/
// log1p/sqrt implementations.  This is a straightforward composition
// (a few ulp), added for the WinCE port whose libc-min surface
// includes the hyperbolic functions (design/libc-migration.md
// stage L2); a correctly-rounded implementation can replace it
// without changing the entrypoint.

#ifndef LLVM_LIBC_SRC___SUPPORT_MATH_ASINH_H
#define LLVM_LIBC_SRC___SUPPORT_MATH_ASINH_H

#include "src/__support/FPUtil/FPBits.h"
#include "src/__support/macros/config.h"
#include "src/__support/math/log.h"
#include "src/__support/math/log1p.h"
#include "src/__support/math/sqrt.h"

namespace LIBC_NAMESPACE_DECL {
namespace math {

LIBC_INLINE double asinh(double x) {
  using FPBits = fputil::FPBits<double>;
  FPBits xbits(x);
  bool negative = xbits.sign() == Sign::NEG;
  xbits.set_sign(Sign::POS);
  double ax = xbits.get_val();
  if (xbits.is_nan())
    return x + x;
  double result;
  if (ax > 0x1.0p27) {
    result = log(ax) + 0.6931471805599453; // log(2ax)
  } else if (ax < 2.0) {
    result = log1p(ax + (ax * ax) / (sqrt(ax * ax + 1.0) + 1.0));
  } else {
    result = log(ax + sqrt(ax * ax + 1.0));
  }
  return negative ? -result : result;
}
} // namespace math
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_MATH_ASINH_H
