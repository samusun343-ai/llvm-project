//===-- WinCE implementation of clone -------------------------*- C++ -*-===//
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

#include "src/sched/clone.h"
#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/posix2.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, clone,
                   (int (*fn)(void *), void *stack, int flags, void *arg,
                    ...)) {
  __builtin_va_list ap;
  __builtin_va_start(ap, arg);
  int *parent_tid = __builtin_va_arg(ap, int *);
  void *tls = __builtin_va_arg(ap, void *);
  int *child_tid = __builtin_va_arg(ap, int *);
  __builtin_va_end(ap);
  int32_t pid = 0;
  int rc = wince::posix2::clone_impl(fn, arg, flags, stack, &pid,
                                     parent_tid, child_tid, tls);
  if (rc != 0) { libc_errno = rc; return -1; }
  return pid;
}

} // namespace LIBC_NAMESPACE_DECL
