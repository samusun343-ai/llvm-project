//===-- WinCE implementation of wait -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// wait() is waitpid(-1, status, 0) over the spawn child registry.

#include "src/sys/wait/wait.h"

#include "src/__support/OSUtil/wince/process.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(pid_t, wait, (int *waitstatus)) {
  int error = 0;
  pid_t result = wince::proc_waitpid(-1, waitstatus, 0, &error);
  if (result < 0)
    libc_errno = error;
  return result;
}

} // namespace LIBC_NAMESPACE_DECL
