//===-- WinCE implementation of getitimer -------------------------*- C++ -*-===//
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

#include "src/sys/time/getitimer.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/struct_itimerval.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, getitimer, (int which, struct itimerval *curr_value)) {
int64_t sec = 0, usec = 0, interval_sec = 0, interval_usec = 0;
  int rc = wince::ext::getitimer_impl(which, &sec, &usec, &interval_sec,
                                      &interval_usec);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  if (curr_value != nullptr) {
    curr_value->it_value.tv_sec = sec;
    curr_value->it_value.tv_usec = usec;
    curr_value->it_interval.tv_sec = interval_sec;
    curr_value->it_interval.tv_usec = interval_usec;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
