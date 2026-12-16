//===-- WinCE implementation of posix_spawnattr_setflags -------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/spawn/posix_spawnattr_setflags.h"

#include "src/__support/OSUtil/wince/process.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, posix_spawnattr_setflags, (posix_spawnattr_t *attr, short flags)) {
  return wince::spawnattr_setflags(reinterpret_cast<wince::SpawnAttr *>(attr),
                                    flags);
}

} // namespace LIBC_NAMESPACE_DECL
