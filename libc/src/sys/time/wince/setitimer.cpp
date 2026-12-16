//===-- WinCE implementation of setitimer -------------------------*- C++ -*-===//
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

#include "src/sys/time/setitimer.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/struct_itimerval.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, setitimer, (int which, const struct itimerval *new_value, struct itimerval *old_value)) {
if (new_value == nullptr) {
    libc_errno = EINVAL;
    return -1;
  }
  int64_t old_sec = 0, old_usec = 0, old_interval_sec = 0,
          old_interval_usec = 0;
  int rc = wince::ext::setitimer_impl(
      which, new_value->it_value.tv_sec, new_value->it_value.tv_usec,
      new_value->it_interval.tv_sec, new_value->it_interval.tv_usec, &old_sec,
      &old_usec, &old_interval_sec, &old_interval_usec);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  if (old_value != nullptr) {
    old_value->it_value.tv_sec = old_sec;
    old_value->it_value.tv_usec = old_usec;
    old_value->it_interval.tv_sec = old_interval_sec;
    old_value->it_interval.tv_usec = old_interval_usec;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
