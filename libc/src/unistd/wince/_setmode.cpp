//===-- WinCE implementation of _setmode ----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/unistd/_setmode.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, _setmode, (int fd, int mode)) {
  (void)mode; // everything is binary; _O_TEXT is accepted, ignored
  if (!wince::fd_is_open(fd)) {
    libc_errno = EBADF;
    return -1;
  }
  return wince::O_BINARY_V;
}

} // namespace LIBC_NAMESPACE_DECL
