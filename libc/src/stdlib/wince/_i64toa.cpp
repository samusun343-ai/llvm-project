//===-- WinCE implementation of _i64toa -----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdlib/_i64toa.h"

#include "src/stdlib/wince/itoa_utils.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(char *, _i64toa, (long long value, char *buf, int radix)) {
  // MSVC: the sign is only honoured for radix 10.
  if (radix == 10 && value < 0)
    return wince::u64_to_str(
        0ULL - static_cast<unsigned long long>(value), buf, radix, true);
  return wince::u64_to_str(static_cast<unsigned long long>(value), buf,
                           radix, false);
}

} // namespace LIBC_NAMESPACE_DECL
