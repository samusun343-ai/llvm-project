//===-- Implementation of lgammal -------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/math/lgammal.h"
#include "src/__support/math/lgamma.h"

namespace LIBC_NAMESPACE_DECL {

// long double is 64-bit IEEE (== double) on the targets that
// select this entrypoint (WinCE ARM soft-float, stage L6); the
// wrapper is the double implementation, as in libc-min.
LLVM_LIBC_FUNCTION(long double, lgammal, (long double x)) {
  static_assert(sizeof(long double) == sizeof(double),
                "lgammal requires long double == double");
  return static_cast<long double>(math::lgamma(static_cast<double>(x)));
}

} // namespace LIBC_NAMESPACE_DECL
