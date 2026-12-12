//===-- Implementation header for atanh ---------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Double-precision atanh, composed from the existing exp/expm1/log/
// log1p/sqrt implementations.  This is a straightforward composition
// (a few ulp), added for the WinCE port whose libc-min surface
// includes the hyperbolic functions (design/libc-migration.md
// stage L2); a correctly-rounded implementation can replace it
// without changing the entrypoint.

#ifndef LLVM_LIBC_SRC___SUPPORT_MATH_ATANH_H
#define LLVM_LIBC_SRC___SUPPORT_MATH_ATANH_H

#include "src/__support/FPUtil/FPBits.h"
#include "src/__support/macros/config.h"
#include "src/__support/FPUtil/FEnvImpl.h"
#include "hdr/errno_macros.h"
#include "hdr/fenv_macros.h"
#include "src/__support/math/log1p.h"

namespace LIBC_NAMESPACE_DECL {
namespace math {

LIBC_INLINE double atanh(double x) {
  using FPBits = fputil::FPBits<double>;
  FPBits xbits(x);
  bool negative = xbits.sign() == Sign::NEG;
  xbits.set_sign(Sign::POS);
  double ax = xbits.get_val();
  if (xbits.is_nan())
    return x + x;
  if (ax > 1.0) {
    fputil::set_errno_if_required(EDOM);
    fputil::raise_except_if_required(FE_INVALID);
    return FPBits::quiet_nan().get_val();
  }
  if (ax == 1.0) {
    fputil::set_errno_if_required(ERANGE);
    fputil::raise_except_if_required(FE_DIVBYZERO);
    double inf = FPBits::inf().get_val();
    return negative ? -inf : inf;
  }
  double result = 0.5 * log1p((2.0 * ax) / (1.0 - ax));
  return negative ? -result : result;
}
} // namespace math
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_MATH_ATANH_H
