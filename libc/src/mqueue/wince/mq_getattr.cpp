//===-- WinCE implementation of mq_getattr -------------------------*- C++ -*-===//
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

#include "src/mqueue/mq_getattr.h"
#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/posix2.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, mq_getattr, (mqd_t mqdes, struct mq_attr *mqstat)) {
  int rc = wince::posix2::mq_getattr_impl(
      mqdes, reinterpret_cast<wince::posix2::MqAttr *>(mqstat));
  if (rc != 0) { libc_errno = rc; return -1; }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
