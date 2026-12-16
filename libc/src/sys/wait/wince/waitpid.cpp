//===-- WinCE implementation of waitpid -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Real wait over the spawn child registry (process.h): POSIX-encoded
// status, WNOHANG, ECHILD when there is no such child.

#include "src/sys/wait/waitpid.h"

#include "src/__support/OSUtil/wince/process.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(pid_t, waitpid, (pid_t pid, int *waitstatus, int options)) {
  int error = 0;
  pid_t result = wince::proc_waitpid(pid, waitstatus, options, &error);
  if (result < 0)
    libc_errno = error;
  return result;
}

} // namespace LIBC_NAMESPACE_DECL
