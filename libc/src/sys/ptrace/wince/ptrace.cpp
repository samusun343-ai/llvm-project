//===-- WinCE implementation of ptrace -------------------------*- C++ -*-===//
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

#include "src/sys/ptrace/ptrace.h"
#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/posix2.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(long, ptrace, (int request, ...)) {
  __builtin_va_list ap;
  __builtin_va_start(ap, request);
  int pid = __builtin_va_arg(ap, int);
  void *addr = __builtin_va_arg(ap, void *);
  void *data = __builtin_va_arg(ap, void *);
  __builtin_va_end(ap);
  int error = 0;
  long rc = wince::posix2::ptrace_impl(request, pid, addr, data, &error);
  if (error != 0)
    libc_errno = error;
  return rc;
}

} // namespace LIBC_NAMESPACE_DECL
