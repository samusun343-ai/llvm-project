//===-- WinCE implementation of setrlimit -------------------------*- C++ -*-===//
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

#include "src/sys/resource/setrlimit.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/struct_rlimit.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, setrlimit, (int resource, const struct rlimit *rlim)) {
if (rlim == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  wince::ext::RLimit in{rlim->rlim_cur, rlim->rlim_max};
  int rc = wince::ext::setrlimit_impl(resource, &in);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
