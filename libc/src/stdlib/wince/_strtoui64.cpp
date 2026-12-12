//===-- WinCE implementation of _strtoui64 --------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdlib/_strtoui64.h"

#include "src/__support/str_to_integer.h"
#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(unsigned long long, _strtoui64,
                   (const char *str, char **endptr, int base)) {
  auto result = internal::strtointeger<unsigned long long>(str, base);
  if (result.has_error())
    libc_errno = result.error;
  if (endptr != nullptr && result.error != EINVAL)
    *endptr = const_cast<char *>(str + result.parsed_len);
  return result;
}

} // namespace LIBC_NAMESPACE_DECL
