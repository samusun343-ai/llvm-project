//===-- WinCE implementation of kevent -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX completion surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/posix2_*.cpp), which carries
// the emulation semantics and their stated limits (posix2.h).

#include "src/sys/event/kevent.h"
#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/posix2.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, kevent,
                   (int kq, const struct kevent *changelist, int nchanges,
                    struct kevent *eventlist, int nevents,
                    const struct timespec *timeout)) {
  // Public struct kevent layout == posix2::KEvent (sys/event.h).
  int64_t timeout_ns = 0;
  if (timeout != nullptr) {
    const auto *ts = reinterpret_cast<const int64_t *>(timeout);
    timeout_ns = ts[0] * 1000000000LL + ts[1];
  }
  int count = 0;
  int rc = wince::posix2::kevent_impl(
      kq, reinterpret_cast<const wince::posix2::KEvent *>(changelist),
      nchanges, reinterpret_cast<wince::posix2::KEvent *>(eventlist),
      nevents, timeout_ns, timeout != nullptr, &count);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return count;
}

} // namespace LIBC_NAMESPACE_DECL
