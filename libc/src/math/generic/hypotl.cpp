//===-- Implementation of hypotl --------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/math/hypotl.h"
#include "src/__support/math/hypot.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(long double, hypotl, (long double x, long double y)) {
  static_assert(sizeof(long double) == sizeof(double),
                "hypotl requires long double == double");
  return static_cast<long double>(
      math::hypot(static_cast<double>(x), static_cast<double>(y)));
}

} // namespace LIBC_NAMESPACE_DECL
