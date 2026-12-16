//===-- WinCE implementation of sem_timedwait -------------------------*- C++ -*-===//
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

#include "src/semaphore/sem_timedwait.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/sem_t.h"
#include "hdr/types/struct_timespec.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, sem_timedwait, (sem_t *sem, const struct timespec *abs_timeout)) {
if (abs_timeout == nullptr) {
    libc_errno = EINVAL;
    return -1;
  }
  int rc = wince::ext::sem_timedwait_impl(
      sem, abs_timeout->tv_sec, static_cast<int32_t>(abs_timeout->tv_nsec));
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
