//===-- MSVC _itoa family helper --------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): shared conversion for
// _itoa/_ltoa/_ultoa/_i64toa/_ui64toa, ported from
// libc-min/src/stdlib.c.  Radix outside 2..36 yields an empty
// string (MSVC leaves the buffer contents unspecified there; the
// empty string is the honest, testable choice libc-min made).

#ifndef LLVM_LIBC_SRC_STDLIB_WINCE_ITOA_UTILS_H
#define LLVM_LIBC_SRC_STDLIB_WINCE_ITOA_UTILS_H

#include "src/__support/macros/attributes.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {

LIBC_INLINE char *u64_to_str(unsigned long long value, char *buf, int radix,
                             bool negative) {
  static const char digits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
  char rev[66];
  int n = 0;
  if (radix < 2 || radix > 36) {
    buf[0] = 0;
    return buf;
  }
  if (value == 0)
    rev[n++] = '0';
  while (value != 0) {
    rev[n++] = digits[value % static_cast<unsigned>(radix)];
    value /= static_cast<unsigned>(radix);
  }
  char *out = buf;
  if (negative)
    *out++ = '-';
  while (n > 0)
    *out++ = rev[--n];
  *out = 0;
  return buf;
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_STDLIB_WINCE_ITOA_UTILS_H
