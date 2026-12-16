//===-- Definition of struct timespec -------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_TYPES_STRUCT_TIMESPEC_H
#define LLVM_LIBC_TYPES_STRUCT_TIMESPEC_H

#if defined(__APPLE__)
// Darwin provides its own definition for struct timespec. Include it directly
// to ensure type compatibility and avoid redefinition errors.
#include <sys/_types/_timespec.h>
#else
#include "time_t.h"

struct timespec {
  time_t tv_sec; /* Seconds.  */
#if defined(__WINCE__)
  /* POSIX long.  The 64-bit form below is the Linux
   * __kernel_timespec layout; on WinCE there is no kernel
   * timespec, and the Rust libc crate (like every 32-bit POSIX
   * timespec) declares tv_nsec as c_long, leaving the tail
   * padding uninitialised.  Reading it as int64 made nanosleep
   * see garbage nanoseconds depending on stack contents:
   * std::thread::sleep worked until a condvar timeout left a
   * nonzero word in the padding, then hung (measured
   * 2026-12-16, probe-f/l).  Size/alignment are unchanged
   * (16/8), so struct stat and itimerspec layouts do not move. */
  long tv_nsec;
#else
  /* Nanoseconds. Forced to 64-bit to match __kernel_timespec layout (C23
   * compliant). */
  __INT64_TYPE__ tv_nsec;
#endif
};
#endif // __APPLE__

#endif // LLVM_LIBC_TYPES_STRUCT_TIMESPEC_H
