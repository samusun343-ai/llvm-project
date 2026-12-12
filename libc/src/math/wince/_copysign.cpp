//===-- WinCE implementation of _copysign ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS layer, libc-min semantics.

#include "src/math/_copysign.h"

#include "src/math/copysign.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(double, _copysign, (double x, double y)) {
  return LIBC_NAMESPACE::copysign(x, y);
}

} // namespace LIBC_NAMESPACE_DECL
