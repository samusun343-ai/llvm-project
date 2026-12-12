//===-- WinCE implementation of statvfs -------------------------*- C++ -*-===//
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

#include "src/sys/statvfs/statvfs.h"

#include "src/__support/OSUtil/wince/posix.h"
#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, statvfs, (const char *__restrict path, struct statvfs *__restrict buf)) {
  if (buf == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  wince::StatvfsResult result;
  int rc = wince::statvfs_path(path, &result);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  *buf = {};
  buf->f_bsize = 1; // OS reports byte counts only
  buf->f_frsize = 1;
  buf->f_blocks = static_cast<fsblkcnt_t>(result.blocks);
  buf->f_bfree = static_cast<fsblkcnt_t>(result.bfree);
  buf->f_bavail = static_cast<fsblkcnt_t>(result.bavail);
  buf->f_namemax = 255;
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
