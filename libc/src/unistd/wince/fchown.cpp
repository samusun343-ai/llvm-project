//===-- WinCE implementation of fchown -------------------------*- C++ -*-===//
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

#include "src/unistd/fchown.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/posix.h"
#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, fchown, (int fildes, uid_t owner, gid_t group)) {
  wince::StatResult st;
  int rc = wince::stat_fd(fildes, &st);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  if ((owner == static_cast<uid_t>(-1) || owner == 0) &&
      (group == static_cast<gid_t>(-1) || group == 0))
    return 0;
  libc_errno = EPERM;
  return -1;
}

} // namespace LIBC_NAMESPACE_DECL
