//===-- WinCE implementation of _wcsupr -----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/wchar/_wcsupr.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(wchar_t *, _wcsupr, (wchar_t *s)) {
  for (wchar_t *p = s; *p; ++p)
    if (*p >= L'a' && *p <= L'z')
      *p = static_cast<wchar_t>(*p - (L'a' - L'A'));
  return s;
}

} // namespace LIBC_NAMESPACE_DECL
