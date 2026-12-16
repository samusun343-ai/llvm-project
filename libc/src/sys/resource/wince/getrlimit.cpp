//===-- WinCE implementation of getrlimit -------------------------*- C++ -*-===//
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

#include "src/sys/resource/getrlimit.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/struct_rlimit.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, getrlimit, (int resource, struct rlimit *rlim)) {
wince::ext::RLimit out;
  int rc = wince::ext::getrlimit_impl(resource, &out);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  rlim->rlim_cur = out.cur;
  rlim->rlim_max = out.max;
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
