//===-- WinCE implementation of getsid -------------------------*- C++ -*-===//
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

#include "src/unistd/getsid.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/process.h"
#include "hdr/types/pid_t.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(pid_t, getsid, (pid_t pid)) {
int error = 0;
  int32_t sid = wince::proc_getsid(pid, &error);
  if (sid < 0) {
    libc_errno = error;
    return -1;
  }
  return sid;
}

} // namespace LIBC_NAMESPACE_DECL
