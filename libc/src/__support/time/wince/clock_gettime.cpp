//===-- WinCE internal clock_gettime ---------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/__support/time/clock_gettime.h"

#include "hdr/errno_macros.h"
#include "hdr/time_macros.h"
#include "hdr/types/clockid_t.h"
#include "hdr/types/struct_timespec.h"
#include "src/__support/common.h"
#include "src/__support/error_or.h"
#include "src/__support/macros/config.h"
#include "src/__support/time/wince/clock_impl.h"

namespace LIBC_NAMESPACE_DECL {
namespace internal {

ErrorOr<int> clock_gettime(clockid_t clockid, timespec *ts) {
  if (ts == nullptr)
    return Error(EFAULT);
  int64_t ns;
  switch (clockid) {
  case CLOCK_REALTIME:
    ns = wince::realtime_ns();
    break;
  case CLOCK_MONOTONIC:
  case CLOCK_PROCESS_CPUTIME_ID:
  case CLOCK_THREAD_CPUTIME_ID:
    ns = wince::monotonic_ns();
    break;
  default:
    return Error(EINVAL);
  }
  ts->tv_sec = static_cast<decltype(ts->tv_sec)>(ns / 1000000000LL);
  ts->tv_nsec = static_cast<decltype(ts->tv_nsec)>(ns % 1000000000LL);
  if (ts->tv_nsec < 0) {
    ts->tv_nsec += 1000000000L;
    ts->tv_sec -= 1;
  }
  return 0;
}

} // namespace internal
} // namespace LIBC_NAMESPACE_DECL
