//===-- WinCE implementation of mq_receive -------------------------*- C++ -*-===//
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

#include "src/mqueue/mq_receive.h"
#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/posix2.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(long, mq_receive,
                   (mqd_t mqdes, char *msg_ptr, unsigned msg_len,
                    unsigned *msg_prio)) {
  size_t done = 0;
  int rc = wince::posix2::mq_receive_impl(
      mqdes, msg_ptr, msg_len, msg_prio,
      0, &done);
  if (rc != 0) { libc_errno = rc; return -1; }
  return static_cast<long>(done);
}

} // namespace LIBC_NAMESPACE_DECL
