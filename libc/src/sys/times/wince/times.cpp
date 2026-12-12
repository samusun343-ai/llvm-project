//===-- WinCE implementation of times -------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L6 (design/locale.md): WinCE exposes no per-process CPU
// accounting and there are no child processes to reap, so
// tms_utime carries the monotonic elapsed time since the first
// times() call (the same approximation
// clock_gettime(CLOCK_PROCESS_CPUTIME_ID) makes) and the other
// fields are zero.  Units are clock ticks at
// sysconf(_SC_CLK_TCK) == 1000 (milliseconds).

#include "src/sys/times/times.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"
#include "src/__support/time/wince/clock_impl.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(clock_t, times, (struct tms *buf)) {
  static int64_t origin_ns = -1;
  int64_t ns = wince::monotonic_ns();
  if (origin_ns < 0)
    origin_ns = ns;
  clock_t elapsed_ms = static_cast<clock_t>((ns - origin_ns) / 1000000);
  if (buf) {
    buf->tms_utime = elapsed_ms;
    buf->tms_stime = 0;
    buf->tms_cutime = 0;
    buf->tms_cstime = 0;
  }
  return elapsed_ms;
}

} // namespace LIBC_NAMESPACE_DECL
