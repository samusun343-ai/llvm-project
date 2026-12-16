//===-- WinCE implementation of prctl -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX extension surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/ext.cpp), which carries the
// emulation semantics and their stated limits.  prctl is variadic
// in the public header; the trailing arguments are read as
// unsigned long, matching the Linux calling convention.

#include "src/sys/prctl/prctl.h"

#include <stdarg.h>

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, prctl, (int option, ...)) {
  va_list ap;
  va_start(ap, option);
  unsigned long arg2 = va_arg(ap, unsigned long);
  unsigned long arg3 = va_arg(ap, unsigned long);
  unsigned long arg4 = va_arg(ap, unsigned long);
  unsigned long arg5 = va_arg(ap, unsigned long);
  va_end(ap);
  int error = 0;
  int rc = wince::ext::prctl_impl(option, arg2, arg3, arg4, arg5, &error);
  if (rc < 0)
    libc_errno = error;
  return rc;
}

} // namespace LIBC_NAMESPACE_DECL
