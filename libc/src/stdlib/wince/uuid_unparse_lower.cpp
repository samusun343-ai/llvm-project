//===-- WinCE implementation of uuid_unparse_lower ------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdlib/uuid_unparse_lower.h"

#include "src/stdlib/wince/uuid_utils.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(void, uuid_unparse_lower,
                   (const unsigned char *uu, char *out)) {
  wince::uuid_unparse_case(uu, out, false);
}

} // namespace LIBC_NAMESPACE_DECL
