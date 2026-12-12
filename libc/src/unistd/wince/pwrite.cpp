//===-- WinCE implementation of pwrite -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L3 (design/libc-migration.md): thin entrypoint over the
// WinCE OS layer (src/__support/OSUtil/wince/), which carries the
// libc-min file.c/posix.c semantics.

#include "src/unistd/pwrite.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(ssize_t, pwrite, (int fd, const void *buf, size_t count, off_t offset)) {
  wince::IoResult result = wince::fd_pwrite(fd, buf, count, offset);
  if (result.error != 0) {
    libc_errno = result.error;
    return -1;
  }
  return static_cast<ssize_t>(result.value);
}

} // namespace LIBC_NAMESPACE_DECL
