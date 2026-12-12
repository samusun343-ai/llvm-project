//===-- WinCE implementation of _stat -------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/sys/stat/_stat.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/posix.h"
#include "hdr/types/struct_stat.h"
#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

namespace {
int fill_public_stat(const wince::StatResult &st, struct stat *buf) {
  *buf = {};
  buf->st_dev = static_cast<dev_t>(st.dev);
  buf->st_ino = static_cast<ino_t>(st.ino);
  buf->st_mode = static_cast<mode_t>(st.mode);
  buf->st_nlink = static_cast<nlink_t>(st.nlink);
  buf->st_uid = 0;
  buf->st_gid = 0;
  buf->st_rdev = 0;
  buf->st_size = static_cast<off_t>(st.size);
  buf->st_atim.tv_sec = static_cast<time_t>(st.atime_sec);
  buf->st_atim.tv_nsec = st.atime_nsec;
  buf->st_mtim.tv_sec = static_cast<time_t>(st.mtime_sec);
  buf->st_mtim.tv_nsec = st.mtime_nsec;
  buf->st_ctim.tv_sec = static_cast<time_t>(st.ctime_sec);
  buf->st_ctim.tv_nsec = st.ctime_nsec;
  buf->st_blksize = 4096;
  buf->st_blocks = static_cast<blkcnt_t>((st.size + 511) / 512);
  return 0;
}
} // namespace

LLVM_LIBC_FUNCTION(int, _stat, (const char *path, struct stat *buf)) {
  // Our struct stat layout, NOT the MSVC struct _stat layout:
  // code that includes <sys/stat.h> gets a consistent pair.
  if (buf == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  wince::StatResult st;
  int rc = wince::stat_at(wince::AT_FDCWD_VALUE, path, &st);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return fill_public_stat(st, buf);
}

} // namespace LIBC_NAMESPACE_DECL
