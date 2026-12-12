//===-- WinCE implementation of uuid_is_null ------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdlib/uuid_is_null.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, uuid_is_null, (const unsigned char *uu)) {
  for (int i = 0; i < 16; ++i)
    if (uu[i] != 0)
      return 0;
  return 1;
}

} // namespace LIBC_NAMESPACE_DECL
