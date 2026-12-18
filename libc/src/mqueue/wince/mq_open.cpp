//===-- WinCE implementation of mq_open -------------------------*- C++ -*-===//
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

#include "src/mqueue/mq_open.h"
#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/posix2.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(mqd_t, mq_open, (const char *name, int oflag, ...)) {
  unsigned mode = 0;
  const void *attr = nullptr;
  if ((oflag & 0x40) != 0) { // O_CREAT: mode + attr follow
    __builtin_va_list ap;
    __builtin_va_start(ap, oflag);
    mode = __builtin_va_arg(ap, unsigned);
    attr = __builtin_va_arg(ap, const void *);
    __builtin_va_end(ap);
  }
  int fd = wince::posix2::mq_open_impl(
      name, oflag, mode,
      reinterpret_cast<const wince::posix2::MqAttr *>(attr));
  if (fd < 0)
    libc_errno = -fd;
  return fd;
}

} // namespace LIBC_NAMESPACE_DECL
