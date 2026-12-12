//===-- UUID generation/formatting helper -----------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): version 4 UUIDs from the
// device CSPRNG (rand_s via wince::get_entropy), ported from
// libc-min/src/stdlib.c.  No time/MAC-based generation: there is
// no stable node identity to embed, and version 1 would leak one.
// The public declarations live in the sysroot extension header
// <uuid/uuid.h>; uuid_t there is unsigned char[16], which is why
// the entrypoints take unsigned char *.

#ifndef LLVM_LIBC_SRC_STDLIB_WINCE_UUID_UTILS_H
#define LLVM_LIBC_SRC_STDLIB_WINCE_UUID_UTILS_H

#include "src/__support/OSUtil/wince/posix.h"
#include "src/__support/macros/attributes.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {

// Returns 0 on success; on CSPRNG failure the UUID is zeroed and
// -1 is returned (uuid_generate_time_safe semantics).
LIBC_INLINE int uuid_generate_v4(unsigned char *out) {
  if (get_entropy(out, 16) != 0) {
    for (int i = 0; i < 16; ++i)
      out[i] = 0;
    return -1;
  }
  out[6] = static_cast<unsigned char>((out[6] & 0x0f) | 0x40); // version 4
  out[8] = static_cast<unsigned char>((out[8] & 0x3f) | 0x80); // variant 10xx
  return 0;
}

LIBC_INLINE void uuid_unparse_case(const unsigned char *uu, char *out,
                                   bool upper) {
  static const char lo[] = "0123456789abcdef";
  static const char hi[] = "0123456789ABCDEF";
  const char *digits = upper ? hi : lo;
  int pos = 0;
  for (int i = 0; i < 16; ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10)
      out[pos++] = '-';
    out[pos++] = digits[uu[i] >> 4];
    out[pos++] = digits[uu[i] & 0x0f];
  }
  out[pos] = '\0';
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_STDLIB_WINCE_UUID_UTILS_H
