//===-- WinCE implementation of wait3 -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX extension surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/ext.cpp), which carries the
// emulation semantics and their stated limits.

#include "src/sys/wait/wait3.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/process.h"
#include "hdr/types/pid_t.h"
#include "hdr/types/struct_rusage.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(pid_t, wait3, (int *status, int options, struct rusage *rusage)) {
int error = 0;
  int32_t pid = wince::proc_waitpid(-1, status, options, &error);
  if (pid < 0) {
    libc_errno = error;
    return -1;
  }
  if (rusage != nullptr)
    __builtin_memset(rusage, 0, sizeof(*rusage));
  return pid;
}

} // namespace LIBC_NAMESPACE_DECL
