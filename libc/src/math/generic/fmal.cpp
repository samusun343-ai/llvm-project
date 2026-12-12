//===-- Implementation of fmal ----------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/math/fmal.h"
#include "src/__support/math/fma.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(long double, fmal,
                   (long double x, long double y, long double z)) {
  static_assert(sizeof(long double) == sizeof(double),
                "fmal requires long double == double");
  return static_cast<long double>(math::fma(
      static_cast<double>(x), static_cast<double>(y),
      static_cast<double>(z)));
}

} // namespace LIBC_NAMESPACE_DECL
