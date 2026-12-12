//===-- WinCE implementation of clock_getres -------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/time/clock_getres.h"

#include "hdr/errno_macros.h"
#include "hdr/time_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/time/wince/clock_impl.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, clock_getres, (clockid_t clockid, timespec *res)) {
  if (clockid != CLOCK_REALTIME && clockid != CLOCK_MONOTONIC &&
      clockid != CLOCK_PROCESS_CPUTIME_ID &&
      clockid != CLOCK_THREAD_CPUTIME_ID) {
    libc_errno = EINVAL;
    return -1;
  }
  if (res != nullptr) {
    // FILETIME granularity is 100ns; QPC is at least that fine in
    // practice, the GetTickCount fallback is 1ms.  Report the
    // coarser bound that always holds.
    res->tv_sec = 0;
    res->tv_nsec = wince::has_qpc() ? 100 : 1000000;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
