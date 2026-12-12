//===-- WinCE implementation of uuid_compare ------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdlib/uuid_compare.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, uuid_compare,
                   (const unsigned char *uu1, const unsigned char *uu2)) {
  for (int i = 0; i < 16; ++i)
    if (uu1[i] != uu2[i])
      return static_cast<int>(uu1[i]) - static_cast<int>(uu2[i]);
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
