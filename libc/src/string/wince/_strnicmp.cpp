//===-- WinCE implementation of _strnicmp ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS layer, libc-min semantics.

#include "src/string/_strnicmp.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

namespace {
// ASCII-only case folding, matching the C-locale behaviour of the
// rest of this libc; bytes >= 0x80 compare as themselves.
int ascii_lower(int c) {
  return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}
} // namespace

LLVM_LIBC_FUNCTION(int, _strnicmp, (const char *s1, const char *s2, size_t n)) {
  const unsigned char *a = reinterpret_cast<const unsigned char *>(s1);
  const unsigned char *b = reinterpret_cast<const unsigned char *>(s2);
  for (size_t i = 0; i < n; ++i) {
    int ca = ascii_lower(a[i]);
    int cb = ascii_lower(b[i]);
    if (ca != cb)
      return ca - cb;
    if (a[i] == 0)
      return 0;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
