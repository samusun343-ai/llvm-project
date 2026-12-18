//===-- WinCE implementation of vfork -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX completion surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/posix2_*.cpp), which carries
// the emulation semantics and their stated limits (posix2.h).

#include "src/unistd/vfork.h"
#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/posix2.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "hdr/types/pid_t.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(pid_t, vfork, ()) {
  // Broker child (posix2_fork.cpp): real child pid, inherited
  // cwd/env/fds, waitpid/kill/job control; the child does not
  // resume here with a copy of memory, and the parent is not
  // suspended until exec/exit -- the broker cannot exec/exit
  // until the parent drives it, so suspension would deadlock
  // (stated Partial limits, posix2.h).
  int32_t pid = 0;
  int rc = wince::posix2::fork_impl(&pid, true);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return pid;
}

} // namespace LIBC_NAMESPACE_DECL
