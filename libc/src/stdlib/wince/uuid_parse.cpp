//===-- WinCE implementation of uuid_parse --------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdlib/uuid_parse.h"

#include "src/__support/common.h"

#include <stddef.h>
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, uuid_parse, (const char *in, unsigned char *uu)) {
  if (in == nullptr)
    return -1;
  size_t len = 0;
  while (in[len])
    ++len;
  if (len != 36)
    return -1;
  int byte = 0;
  for (int i = 0; i < 36;) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (in[i] != '-')
        return -1;
      ++i;
      continue;
    }
    int hi = -1, lo = -1;
    for (int k = 0; k < 2; ++k) {
      char c = in[i + k];
      int v;
      if (c >= '0' && c <= '9')
        v = c - '0';
      else if (c >= 'a' && c <= 'f')
        v = c - 'a' + 10;
      else if (c >= 'A' && c <= 'F')
        v = c - 'A' + 10;
      else
        return -1;
      if (k == 0)
        hi = v;
      else
        lo = v;
    }
    uu[byte++] = static_cast<unsigned char>((hi << 4) | lo);
    i += 2;
  }
  return byte == 16 ? 0 : -1;
}

} // namespace LIBC_NAMESPACE_DECL
