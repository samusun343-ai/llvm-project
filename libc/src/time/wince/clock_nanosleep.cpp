//===-- WinCE implementation of clock_nanosleep -------------------------*- C++ -*-===//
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

#include "src/time/clock_nanosleep.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/clockid_t.h"
#include "hdr/types/struct_timespec.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, clock_nanosleep, (clockid_t clock_id, int flags, const struct timespec *request, struct timespec *remain)) {
if (request == nullptr) {
    libc_errno = EINVAL;
    return EINVAL;
  }
  int64_t remain_sec = 0;
  int32_t remain_nsec = 0;
  int rc = wince::ext::clock_nanosleep_impl(
      clock_id, flags, request->tv_sec,
      static_cast<int32_t>(request->tv_nsec), &remain_sec, &remain_nsec);
  if (remain != nullptr) {
    remain->tv_sec = remain_sec;
    remain->tv_nsec = remain_nsec;
  }
  return rc;
}

} // namespace LIBC_NAMESPACE_DECL
