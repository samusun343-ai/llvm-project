//===-- WinCE implementation of posix_spawnp -------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/spawn/posix_spawnp.h"

#include "src/__support/OSUtil/wince/process.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, posix_spawnp, (pid_t *__restrict pid, const char *__restrict file,
                    const posix_spawn_file_actions_t *file_actions,
                    const posix_spawnattr_t *__restrict attr,
                    char *const *__restrict argv,
                    char *const *__restrict envp)) {
  return wince::proc_spawn(pid, file,
                           reinterpret_cast<const wince::SpawnFileActions *>(
                               file_actions),
                           reinterpret_cast<const wince::SpawnAttr *>(attr),
                           argv, envp, true);
}

} // namespace LIBC_NAMESPACE_DECL
