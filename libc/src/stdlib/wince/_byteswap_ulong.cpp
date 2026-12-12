//===-- WinCE implementation of _byteswap_ulong ---------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdlib/_byteswap_ulong.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(unsigned long, _byteswap_ulong, (unsigned long value)) {
  unsigned int v = static_cast<unsigned int>(value);
  return ((v >> 24) & 0xffu) | ((v >> 8) & 0xff00u) |
         ((v << 8) & 0xff0000u) | ((v << 24) & 0xff000000u);
}

} // namespace LIBC_NAMESPACE_DECL
