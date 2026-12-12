//===-- WinCE implementation of _wcslwr -----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/wchar/_wcslwr.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

namespace {
// ASCII-only case folding, like _stricmp; non-ASCII units compare
// as themselves.
wchar_t ascii_wlower(wchar_t c) {
  return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + (L'a' - L'A')) : c;
}
} // namespace

LLVM_LIBC_FUNCTION(wchar_t *, _wcslwr, (wchar_t *s)) {
  for (wchar_t *p = s; *p; ++p)
    *p = ascii_wlower(*p);
  return s;
}

} // namespace LIBC_NAMESPACE_DECL
