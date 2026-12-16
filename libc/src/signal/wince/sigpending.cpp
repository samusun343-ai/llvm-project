//===-- WinCE implementation of sigpending -------------------------*- C++ -*-===//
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

#include "src/signal/sigpending.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/sigset_t.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, sigpending, (sigset_t *set)) {
wince::ext::SigSet out{};
  int rc = wince::ext::sigpending_impl(&out);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  if (set != nullptr)
    __builtin_memcpy(set, &out, sizeof(out));
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
