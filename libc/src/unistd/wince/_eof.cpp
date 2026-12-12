//===-- WinCE implementation of _eof --------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/unistd/_eof.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/posix.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, _eof, (int fd)) {
  auto pos = wince::fd_seek(fd, 0, 1 /* SEEK_CUR */);
  if (!pos.has_value()) {
    libc_errno = pos.error();
    return -1;
  }
  wince::StatResult st;
  int rc = wince::stat_fd(fd, &st);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return pos.value() >= st.size ? 1 : 0;
}

} // namespace LIBC_NAMESPACE_DECL
