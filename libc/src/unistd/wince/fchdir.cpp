//===-- WinCE implementation of fchdir -------------------------*- C++ -*-===//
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

#include "src/unistd/fchdir.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, fchdir, (int fd)) {
  const char *path = wince::fd_path(fd);
  if (path == nullptr || wince::fd_kind(fd) != wince::FdKind::DIR) {
    libc_errno = wince::fd_is_open(fd) ? ENOTDIR : EBADF;
    return -1;
  }
  int rc = wince::chdir_path(path);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
