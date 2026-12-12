//===-- WinCE implementation of _byteswap_uint64 --------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdlib/_byteswap_uint64.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(unsigned long long, _byteswap_uint64,
                   (unsigned long long value)) {
  unsigned int lo = static_cast<unsigned int>(value);
  unsigned int hi = static_cast<unsigned int>(value >> 32);
  auto swap32 = [](unsigned int v) {
    return ((v >> 24) & 0xffu) | ((v >> 8) & 0xff00u) |
           ((v << 8) & 0xff0000u) | ((v << 24) & 0xff000000u);
  };
  return (static_cast<unsigned long long>(swap32(lo)) << 32) | swap32(hi);
}

} // namespace LIBC_NAMESPACE_DECL
