//===-- WinCE implementation of _wcsnicmp ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/wchar/_wcsnicmp.h"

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

LLVM_LIBC_FUNCTION(int, _wcsnicmp,
                   (const wchar_t *s1, const wchar_t *s2, size_t n)) {
  for (size_t i = 0; i < n; ++i) {
    wchar_t ca = ascii_wlower(s1[i]);
    wchar_t cb = ascii_wlower(s2[i]);
    if (ca != cb)
      return ca < cb ? -1 : 1;
    if (s1[i] == 0)
      return 0;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
