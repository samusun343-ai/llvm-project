//===-- WinCE implementation of gettimeofday -------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/time/gettimeofday.h"

#include "hdr/time_macros.h"
#include "hdr/types/suseconds_t.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/tz.h"
#include "src/__support/time/clock_gettime.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, gettimeofday, (struct timeval *tv, void *tz)) {
  if (tz != nullptr) {
    // struct timezone { int tz_minuteswest; int tz_dsttime; } --
    // the generated header types the argument as void *, so fill
    // through the POSIX layout (stage L6: current zone offset).
    struct Timezone {
      int tz_minuteswest;
      int tz_dsttime;
    };
    long off;
    int isdst;
    wince::tz_offset_now(&off, &isdst);
    auto *zone = static_cast<Timezone *>(tz);
    zone->tz_minuteswest = static_cast<int>(-off / 60);
    zone->tz_dsttime = isdst;
  }
  if (tv == nullptr)
    return 0;
  struct timespec ts;
  auto result = internal::clock_gettime(CLOCK_REALTIME, &ts);
  if (!result.has_value()) {
    libc_errno = result.error();
    return -1;
  }
  tv->tv_sec = ts.tv_sec;
  tv->tv_usec = static_cast<suseconds_t>(ts.tv_nsec / 1000);
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
