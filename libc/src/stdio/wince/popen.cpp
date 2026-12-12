//===-- WinCE implementation of popen -------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7: honest ENOSYS form (libc-min semantics).

#include "src/stdio/popen.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(::FILE *, popen, (const char *command, const char *mode)) {
  // No shell and no child processes on WinCE: popen fails
  // honestly with ENOSYS (same contract as system()).
  (void)command;
  (void)mode;
  libc_errno = ENOSYS;
  return nullptr;
}

} // namespace LIBC_NAMESPACE_DECL
