//===-- WinCE implementation of clock --------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/time/clock.h"

#include "hdr/time_macros.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"
#include "src/__support/time/wince/clock_impl.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(clock_t, clock, ()) {
  // CLOCKS_PER_SEC is 1e6: report monotonic microseconds since an
  // arbitrary origin (first call), wrapping as clock_t requires.
  static int64_t origin_ns = -1;
  int64_t ns = wince::monotonic_ns();
  if (origin_ns < 0)
    origin_ns = ns;
  return static_cast<clock_t>((ns - origin_ns) / 1000);
}

} // namespace LIBC_NAMESPACE_DECL
