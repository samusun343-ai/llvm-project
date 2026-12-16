//===-- WinCE implementation of timerfd_gettime -------------------------*- C++ -*-===//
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

#include "src/sys/timerfd/timerfd_gettime.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/struct_itimerspec.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, timerfd_gettime, (int fd, struct itimerspec *curr_value)) {
int64_t sec = 0, interval_sec = 0;
  int32_t nsec = 0, interval_nsec = 0;
  int rc = wince::ext::timerfd_gettime_impl(fd, &sec, &nsec, &interval_sec,
                                            &interval_nsec);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  if (curr_value != nullptr) {
    curr_value->it_value.tv_sec = sec;
    curr_value->it_value.tv_nsec = nsec;
    curr_value->it_interval.tv_sec = interval_sec;
    curr_value->it_interval.tv_nsec = interval_nsec;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
