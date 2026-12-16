//===-- WinCE implementation of epoll_pwait -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX extension surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/ext.cpp), which carries the
// emulation semantics and their stated limits.

#include "src/sys/epoll/epoll_pwait.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/struct_epoll_event.h"
#include "hdr/types/sigset_t.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, epoll_pwait, (int epfd, struct epoll_event *events, int maxevents, int timeout, const sigset_t *sigmask)) {
(void)sigmask; // no async delivery to mask against
  wince::ext::EpollEvent out[64];
  int want = maxevents < 64 ? maxevents : 64;
  int count = 0;
  int rc = wince::ext::epoll_wait_impl(epfd, out, want, timeout, &count);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  for (int i = 0; i < count; ++i) {
    events[i].events = out[i].events;
    events[i].data.u64 = out[i].data;
  }
  return count;
}

} // namespace LIBC_NAMESPACE_DECL
