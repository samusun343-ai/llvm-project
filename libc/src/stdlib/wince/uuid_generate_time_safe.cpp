//===-- WinCE implementation of uuid_generate_time_safe -------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7: uuid surface (extension header uuid/uuid.h).

#include "src/stdlib/uuid_generate_time_safe.h"

#include "src/stdlib/wince/uuid_utils.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, uuid_generate_time_safe, (unsigned char *out)) {
  return wince::uuid_generate_v4(out);
}

} // namespace LIBC_NAMESPACE_DECL
