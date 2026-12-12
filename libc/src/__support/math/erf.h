//===-- Implementation header for erf ---------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Double erf/erfc were missing upstream (only erff/erfcf16 exist);
// stage L6 of the WinCE migration needs them.  Algorithms ported
// from libc-min/src/math.c: Maclaurin series for |x| < 2.5 and a
// continued fraction for erfc beyond that.  Host-measured
// accuracy: |erf/erfc error| <= 3.4e-15 over [-4, 4] (worst at
// the 2.5 crossover); this is not
// the correctly-rounded treatment the float versions get, and is
// documented as such rather than claimed otherwise.

#ifndef LLVM_LIBC_SRC___SUPPORT_MATH_ERF_H
#define LLVM_LIBC_SRC___SUPPORT_MATH_ERF_H

#include "src/__support/FPUtil/FPBits.h"
#include "src/__support/macros/config.h"
#include "src/__support/math/exp.h"

namespace LIBC_NAMESPACE_DECL {
namespace math {

LIBC_INLINE double erfc(double x);

LIBC_INLINE double erf(double x) {
  using FPBits = fputil::FPBits<double>;
  if (FPBits(x).is_nan())
    return x;
  double ax = x < 0 ? -x : x;
  double r;
  if (ax < 2.5) {
    // Maclaurin series erf(x) = 2/sqrt(pi) * sum (-1)^n x^(2n+1)/(n!(2n+1))
    double sum = ax, term = ax, x2 = ax * ax;
    for (int n = 1; n < 60; ++n) {
      term *= -x2 / n;
      double add = term / (2 * n + 1);
      sum += add;
      if ((add < 0 ? -add : add) < 1e-18)
        break;
    }
    r = sum * 1.12837916709551257390; // 2/sqrt(pi)
  } else {
    r = 1 - erfc(ax);
  }
  return x < 0 ? -r : r;
}

LIBC_INLINE double erfc(double x) {
  using FPBits = fputil::FPBits<double>;
  if (FPBits(x).is_nan())
    return x;
  if (x < 0)
    return 2 - erfc(-x);
  if (x < 2.5)
    return 1 - erf(x);
  // Continued fraction for the complementary error function:
  // erfc(x) = Q(1/2, x^2), Lentz evaluation of the incomplete
  // gamma CF with a = 1/2 and argument x^2 (so b starts at
  // x^2 + 1 - a; libc-min's copy had x + 0.5 here, which is
  // wrong in the tail -- host-checked against the system libm).
  double tiny = 1e-300;
  double b = x * x + 0.5, c = 1 / tiny, d = 1 / b, h = d;
  for (int i = 1; i < 100; ++i) {
    double an = -i * (i - 0.5);
    b += 2;
    d = 1 / (an * d + b);
    c = b + an / c;
    double delta = c * d;
    h *= delta;
    if ((delta - 1 < 0 ? 1 - delta : delta - 1) < 1e-16)
      break;
  }
  return exp(-x * x) * x * h * 0.56418958354775628695; // 1/sqrt(pi)
}

} // namespace math
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_MATH_ERF_H
