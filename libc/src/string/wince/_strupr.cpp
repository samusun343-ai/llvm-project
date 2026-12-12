//===-- WinCE implementation of _strupr -----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS layer, libc-min semantics.

#include "src/string/_strupr.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(char *, _strupr, (char *s)) {
  for (char *p = s; *p; ++p)
    if (*p >= 'a' && *p <= 'z')
      *p = static_cast<char>(*p - ('a' - 'A'));
  return s;
}

} // namespace LIBC_NAMESPACE_DECL
