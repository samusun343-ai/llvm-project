//===-- WinCE implementation of io_uring_enter -------------------------*- C++ -*-===//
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

#include "src/sys/io_uring/io_uring_enter.h"
#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/posix2.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, io_uring_enter,
                   (int fd, unsigned to_submit, unsigned min_complete,
                    unsigned flags, void *sig)) {
  (void)sig;
  int submitted = 0;
  int rc = wince::posix2::io_uring_enter_impl(fd, to_submit, min_complete,
                                              flags, &submitted);
  if (rc != 0) { libc_errno = rc; return -1; }
  return submitted;
}

} // namespace LIBC_NAMESPACE_DECL
