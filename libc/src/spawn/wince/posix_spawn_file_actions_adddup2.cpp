//===-- WinCE implementation of posix_spawn_file_actions_adddup2 -------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/spawn/posix_spawn_file_actions_adddup2.h"

#include "src/__support/OSUtil/wince/process.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, posix_spawn_file_actions_adddup2, (posix_spawn_file_actions_t *actions, int fd, int newfd)) {
  return wince::spawn_actions_adddup2(
      reinterpret_cast<wince::SpawnFileActions *>(actions), fd, newfd);
}

} // namespace LIBC_NAMESPACE_DECL
