//===-- Implementation header for lgamma ------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Double lgamma/tgamma were missing upstream; stage L6 of the
// WinCE migration needs them.  Algorithms ported from
// libc-min/src/math.c: reflection for x < 0.5, shift up to
// x >= 12, then the Stirling series with Bernoulli terms.
// Accuracy is a few ulp, not correctly rounded.  signgam is not
// provided (libc-min did not have it either).

#ifndef LLVM_LIBC_SRC___SUPPORT_MATH_LGAMMA_H
#define LLVM_LIBC_SRC___SUPPORT_MATH_LGAMMA_H

#include "hdr/errno_macros.h"
#include "src/__support/FPUtil/FEnvImpl.h"
#include "src/__support/FPUtil/FPBits.h"
#include "src/__support/macros/config.h"
#include "src/__support/math/exp.h"
#include "src/__support/math/log.h"
#include "src/__support/math/sin.h"
#include "src/__support/math/trunc.h"

namespace LIBC_NAMESPACE_DECL {
namespace math {

LIBC_INLINE double lgamma(double x) {
  using FPBits = fputil::FPBits<double>;
  if (x == trunc(x) && x <= 0) {
    fputil::set_errno_if_required(EDOM);
    return FPBits::inf().get_val();
  }
  if (x < 0.5) {
    // Reflection: Gamma(x)Gamma(1-x) = pi/sin(pi x).
    double s = sin(3.14159265358979323846 * x);
    return log(3.14159265358979323846 / (s < 0 ? -s : s)) - lgamma(1 - x);
  }
  // Shift up to x >= 12, then Stirling series with Bernoulli terms.
  double shift = 0;
  while (x < 12) {
    shift -= log(x);
    x += 1;
  }
  double inv = 1 / x, inv2 = inv * inv;
  double series =
      inv * (1.0 / 12 -
             inv2 * (1.0 / 360 - inv2 * (1.0 / 1260 -
                                         inv2 * (1.0 / 1680 - inv2 / 1188))));
  return (x - 0.5) * log(x) - x + 0.91893853320467274178 // log(sqrt(2pi))
         + series + shift;
}

LIBC_INLINE double lgamma_r(double x, int *signp) {
  // Sign of Gamma(x): positive for x > 0; for x < 0 the reflection
  // formula gives sign(Gamma(x)) = sign(sin(pi x)) because
  // Gamma(1-x) > 0 there.  Poles and NaN report +1.
  int sign = 1;
  if (x < 0 && x != trunc(x))
    sign = sin(3.14159265358979323846 * x) < 0 ? -1 : 1;
  if (signp)
    *signp = sign;
  return lgamma(x);
}

LIBC_INLINE double tgamma(double x) {
  using FPBits = fputil::FPBits<double>;
  if (x == trunc(x) && x <= 0) {
    fputil::set_errno_if_required(EDOM);
    return FPBits::quiet_nan().get_val();
  }
  if (x < 0) {
    // Reflection, keeping the sign.
    double s = sin(3.14159265358979323846 * x);
    return 3.14159265358979323846 / (s * tgamma(1 - x));
  }
  double r = exp(lgamma(x));
  if (FPBits(r).is_inf())
    fputil::set_errno_if_required(ERANGE);
  return r;
}

} // namespace math
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_MATH_LGAMMA_H
