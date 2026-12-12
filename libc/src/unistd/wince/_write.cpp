//===-- WinCE implementation of _write ------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/unistd/_write.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, _write, (int fd, const void *buf, unsigned int count)) {
  wince::IoResult result = wince::fd_write(fd, buf, count);
  if (result.error != 0) {
    libc_errno = result.error;
    return -1;
  }
  return static_cast<int>(result.value);
}

} // namespace LIBC_NAMESPACE_DECL
