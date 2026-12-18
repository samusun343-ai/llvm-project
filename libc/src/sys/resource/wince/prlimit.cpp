//===-- WinCE implementation of prlimit -------------------------*- C++ -*-===//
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

#include "src/sys/resource/prlimit.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/struct_rlimit.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, prlimit, (int pid, int resource, const struct rlimit *new_limit, struct rlimit *old_limit)) {
  wince::ext::RLimit in{};
  wince::ext::RLimit out{};
  if (new_limit != nullptr) {
    in.cur = new_limit->rlim_cur;
    in.max = new_limit->rlim_max;
  }
  int rc = wince::ext::prlimit_impl(pid, resource,
                                    new_limit != nullptr ? &in : nullptr,
                                    old_limit != nullptr ? &out : nullptr);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  if (old_limit != nullptr) {
    old_limit->rlim_cur = out.cur;
    old_limit->rlim_max = out.max;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
