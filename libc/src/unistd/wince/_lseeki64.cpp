//===-- WinCE implementation of _lseeki64 ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/unistd/_lseeki64.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(long long, _lseeki64,
                   (int fd, long long offset, int whence)) {
  auto result = wince::fd_seek(fd, offset, whence);
  if (!result.has_value()) {
    libc_errno = result.error();
    return -1;
  }
  return static_cast<long long>(result.value());
}

} // namespace LIBC_NAMESPACE_DECL
