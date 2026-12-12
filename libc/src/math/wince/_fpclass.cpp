//===-- WinCE implementation of _fpclass ----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS layer, libc-min semantics.

#include "src/math/_fpclass.h"

#include "src/__support/common.h"

#include <stdint.h>
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, _fpclass, (double x)) {
  // _FPCLASS_* values (declared in wince/msvc_compat.h), same
  // numbering MSVC uses.
  uint64_t u = __builtin_bit_cast(uint64_t, x);
  bool sign = (u >> 63) != 0;
  uint64_t exp = (u >> 52) & 0x7ff;
  uint64_t frac = u & ((1ULL << 52) - 1);
  if (exp == 0x7ff) {
    if (frac == 0)
      return sign ? 0x0004 /* _FPCLASS_NINF */ : 0x0200 /* _FPCLASS_PINF */;
    return (frac >> 51) ? 0x0002 /* _FPCLASS_QNAN */
                        : 0x0001 /* _FPCLASS_SNAN */;
  }
  if (exp == 0) {
    if (frac == 0)
      return sign ? 0x0020 /* _FPCLASS_NZ */ : 0x0040 /* _FPCLASS_PZ */;
    return sign ? 0x0010 /* _FPCLASS_ND */ : 0x0080 /* _FPCLASS_PD */;
  }
  return sign ? 0x0008 /* _FPCLASS_NN */ : 0x0100 /* _FPCLASS_PN */;
}

} // namespace LIBC_NAMESPACE_DECL
