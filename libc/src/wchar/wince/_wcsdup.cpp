//===-- WinCE implementation of _wcsdup -----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/wchar/_wcsdup.h"

#include "src/string/allocating_string_utils.h"
#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(wchar_t *, _wcsdup, (const wchar_t *s)) {
  auto dup = internal::strdup(s);
  if (dup)
    return *dup;
  if (s != nullptr)
    libc_errno = ENOMEM;
  return nullptr;
}

} // namespace LIBC_NAMESPACE_DECL
