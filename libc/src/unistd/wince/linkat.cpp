//===-- WinCE implementation of linkat -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// No hard links on this filesystem (same as link()).  Existence
// is still checked first so callers get ENOENT/EEXIST rather than
// a blanket ENOSYS for a path mistake.

#include "src/unistd/linkat.h"

#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, linkat, (int olddirfd, const char *oldpath,
                                 int newdirfd, const char *newpath,
                                 int flags)) {
  (void)flags; // AT_SYMLINK_FOLLOW: no symlinks to follow
  int rc = wince::access_at(olddirfd, oldpath, 0 /* F_OK */);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  if (wince::access_at(newdirfd, newpath, 0) == 0) {
    libc_errno = EEXIST;
    return -1;
  }
  libc_errno = ENOSYS; // no hard links on this filesystem
  return -1;
}

} // namespace LIBC_NAMESPACE_DECL
