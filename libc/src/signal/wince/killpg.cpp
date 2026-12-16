//===-- WinCE implementation of killpg -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// A child's process group is itself (spawn SETPGROUP only
// accepts 0), so killpg(child_pid) is kill(child_pid); killpg(0)
// addresses this process.  Anything else is ESRCH.

#include "src/signal/killpg.h"

#include "src/__support/OSUtil/wince/process.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, killpg, (pid_t pgrp, int sig)) {
  int rc = wince::proc_killpg(pgrp, sig);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
