//===-- WinCE implementation of timerfd_settime -------------------------*- C++ -*-===//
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

#include "src/sys/timerfd/timerfd_settime.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/struct_itimerspec.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, timerfd_settime, (int fd, int flags, const struct itimerspec *new_value, struct itimerspec *old_value)) {
if (new_value == nullptr) {
    libc_errno = EINVAL;
    return -1;
  }
  int64_t old_sec = 0, old_interval_sec = 0;
  int32_t old_nsec = 0, old_interval_nsec = 0;
  int rc = wince::ext::timerfd_settime_impl(
      fd, flags, new_value->it_value.tv_sec,
      static_cast<int32_t>(new_value->it_value.tv_nsec),
      new_value->it_interval.tv_sec,
      static_cast<int32_t>(new_value->it_interval.tv_nsec), &old_sec,
      &old_nsec, &old_interval_sec, &old_interval_nsec);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  if (old_value != nullptr) {
    old_value->it_value.tv_sec = old_sec;
    old_value->it_value.tv_nsec = old_nsec;
    old_value->it_interval.tv_sec = old_interval_sec;
    old_value->it_interval.tv_nsec = old_interval_nsec;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
