//===-- WinCE implementation of posix_spawn_file_actions_addopen -------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/spawn/posix_spawn_file_actions_addopen.h"

#include "src/__support/OSUtil/wince/process.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, posix_spawn_file_actions_addopen, (posix_spawn_file_actions_t *__restrict actions, int fd,
                                       const char *__restrict path, int oflag,
                                       mode_t mode)) {
  return wince::spawn_actions_addopen(
      reinterpret_cast<wince::SpawnFileActions *>(actions), fd, path, oflag,
      mode);
}

} // namespace LIBC_NAMESPACE_DECL
