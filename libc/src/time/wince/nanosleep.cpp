//===-- WinCE implementation of nanosleep ----------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// No asynchronous signal delivery exists on WinCE, so the sleep is
// never interrupted and rem is always zero on success.

#include "src/time/nanosleep.h"

#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, nanosleep, (const timespec *req, timespec *rem)) {
  if (req == nullptr || req->tv_sec < 0 || req->tv_nsec < 0 ||
      req->tv_nsec >= 1000000000L) {
    libc_errno = EINVAL;
    return -1;
  }
  int64_t total_ms =
      static_cast<int64_t>(req->tv_sec) * 1000 +
      (static_cast<int64_t>(req->tv_nsec) + 999999) / 1000000;
  while (total_ms > 0) {
    wince::DWORD chunk = total_ms > 0x7fffffffLL
                             ? 0x7fffffffu
                             : static_cast<wince::DWORD>(total_ms);
    ::Sleep(chunk);
    total_ms -= chunk;
  }
  if (rem != nullptr) {
    rem->tv_sec = 0;
    rem->tv_nsec = 0;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
