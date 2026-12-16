//===-- WinCE implementation of statx -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX extension surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/ext.cpp), which carries the
// emulation semantics and their stated limits.

#include "src/sys/stat/statx.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/struct_statx.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, statx, (int dirfd, const char *path, int flags, unsigned int mask, struct statx *buf)) {
wince::ext::StatxResult out;
  int rc = wince::ext::statx_impl(dirfd, path, flags, mask, &out);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  if (buf == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  __builtin_memset(buf, 0, sizeof(*buf));
  buf->stx_mask = out.mask;
  buf->stx_blksize = out.blksize;
  buf->stx_attributes = out.attributes;
  buf->stx_nlink = out.nlink;
  buf->stx_uid = out.uid;
  buf->stx_gid = out.gid;
  buf->stx_mode = out.mode;
  buf->stx_ino = out.ino;
  buf->stx_size = out.size;
  buf->stx_blocks = out.blocks;
  buf->stx_attributes_mask = out.attributes_mask;
  buf->stx_atime.tv_sec = out.atime_sec;
  buf->stx_atime.tv_nsec = out.atime_nsec;
  buf->stx_btime.tv_sec = out.btime_sec;
  buf->stx_btime.tv_nsec = out.btime_nsec;
  buf->stx_ctime.tv_sec = out.ctime_sec;
  buf->stx_ctime.tv_nsec = out.ctime_nsec;
  buf->stx_mtime.tv_sec = out.mtime_sec;
  buf->stx_mtime.tv_nsec = out.mtime_nsec;
  buf->stx_rdev_major = out.rdev_major;
  buf->stx_rdev_minor = out.rdev_minor;
  buf->stx_dev_major = out.dev_major;
  buf->stx_dev_minor = out.dev_minor;
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
