//===-- WinCE implementation of _ui64toa ----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdlib/_ui64toa.h"

#include "src/stdlib/wince/itoa_utils.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(char *, _ui64toa,
                   (unsigned long long value, char *buf, int radix)) {
  return wince::u64_to_str(value, buf, radix, false);
}

} // namespace LIBC_NAMESPACE_DECL
