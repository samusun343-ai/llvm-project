//===-- WinCE implementation of getloadavg -------------------------*- C++ -*-===//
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

#include "src/stdlib/getloadavg.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"


namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, getloadavg, (double *loadavg, int nelem)) {
if (loadavg == nullptr || nelem <= 0) {
    libc_errno = EINVAL;
    return -1;
  }
  for (int i = 0; i < nelem && i < 3; ++i)
    loadavg[i] = 0.0; // no load accounting on the device
  return nelem < 3 ? nelem : 3;
}

} // namespace LIBC_NAMESPACE_DECL
