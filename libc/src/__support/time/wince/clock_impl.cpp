//===-- WinCE clock backing ------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/__support/time/wince/clock_impl.h"

#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace {

// Seconds between 1601-01-01 and 1970-01-01.
constexpr int64_t FILETIME_UNIX_EPOCH = 11644473600LL;

int64_t qpc_freq() {
  static int64_t freq = -1;
  if (freq < 0) {
    int64_t f = 0;
    freq = (::QueryPerformanceFrequency(&f) && f > 0) ? f : 0;
  }
  return freq;
}

} // namespace

bool has_qpc() { return qpc_freq() > 0; }

int64_t monotonic_ns() {
  int64_t freq = qpc_freq();
  if (freq > 0) {
    int64_t count = 0;
    if (::QueryPerformanceCounter(&count)) {
      // Split to avoid overflow: count/freq seconds plus remainder.
      int64_t sec = count / freq;
      int64_t rem = count % freq;
      return sec * 1000000000LL + rem * 1000000000LL / freq;
    }
  }
  // GetTickCount wraps every 2^32 ms; extend with a high word.
  // The thread mode is SINGLE until stage L4, so a racing update
  // cannot lose a wrap yet; QPC is preferred whenever it exists.
  static uint32_t last_ms = 0;
  static uint64_t high_ms = 0;
  uint32_t now_ms = ::GetTickCount();
  if (now_ms < last_ms)
    high_ms += 1ULL << 32;
  last_ms = now_ms;
  return static_cast<int64_t>(high_ms + now_ms) * 1000000LL;
}

int64_t realtime_ns() {
  WINCE_FILETIME ft;
  ::GetSystemTimeAsFileTime(&ft);
  uint64_t ticks = (static_cast<uint64_t>(ft.high) << 32) | ft.low;
  int64_t unix_ticks =
      static_cast<int64_t>(ticks) - FILETIME_UNIX_EPOCH * 10000000LL;
  return unix_ticks * 100LL;
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
