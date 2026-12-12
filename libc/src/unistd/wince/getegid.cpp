//===-- WinCE implementation of getegid -----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (L3 remainder): no owners on WinCE, like getgid.

#include "src/unistd/getegid.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(gid_t, getegid, ()) {
  return 0; // no owners on WinCE
}

} // namespace LIBC_NAMESPACE_DECL
