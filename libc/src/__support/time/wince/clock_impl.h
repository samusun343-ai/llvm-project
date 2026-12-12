//===-- WinCE clock backing ------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Wall clock: GetSystemTimeAsFileTime (100ns ticks since 1601, UTC).
// Monotonic: QueryPerformanceCounter/Frequency, falling back to
// GetTickCount with 32-bit wrap extension.  Ported from
// libc-min/src/time.c (design/libc-migration.md stage L2); the
// timezone database and device zone are stage L6, so localtime is
// UTC until then.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC___SUPPORT_TIME_WINCE_CLOCK_IMPL_H
#define LLVM_LIBC_SRC___SUPPORT_TIME_WINCE_CLOCK_IMPL_H

#include "src/__support/macros/config.h"

#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {

// Nanoseconds since the Unix epoch (CLOCK_REALTIME).
int64_t realtime_ns();
// Nanoseconds from an arbitrary monotonic origin
// (CLOCK_MONOTONIC and the CPU-time clocks, which the device
// cannot measure per-process; monotonic elapsed is the honest
// approximation and is what steady_clock needs).
int64_t monotonic_ns();
// True when QueryPerformanceCounter is available.
bool has_qpc();

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_TIME_WINCE_CLOCK_IMPL_H
