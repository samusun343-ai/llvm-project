//===-- WinCE implementation of uuid_copy ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdlib/uuid_copy.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(void, uuid_copy,
                   (unsigned char *dst, const unsigned char *src)) {
  for (int i = 0; i < 16; ++i)
    dst[i] = src[i];
}

} // namespace LIBC_NAMESPACE_DECL
