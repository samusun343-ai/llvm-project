//===-- WinCE implementation of sigsuspend -------------------------*- C++ -*-===//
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

#include "src/signal/sigsuspend.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/sigset_t.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, sigsuspend, (const sigset_t *mask)) {
wince::ext::SigSet in{};
  if (mask != nullptr)
    __builtin_memcpy(&in, mask, sizeof(in));
  libc_errno = wince::ext::sigsuspend_impl(&in);
  return -1;
}

} // namespace LIBC_NAMESPACE_DECL
