//===-- WinCE implementation of pwritev -------------------------*- C++ -*-===//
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

#include "src/sys/uio/pwritev.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "hdr/types/struct_iovec.h"
#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

namespace {
bool iov_ok(const struct iovec *iov, int iovcnt) {
  if (iovcnt < 0 || iovcnt > 1024 || (iovcnt > 0 && iov == nullptr))
    return false;
  size_t total = 0;
  for (int i = 0; i < iovcnt; ++i) {
    if (iov[i].iov_base == nullptr && iov[i].iov_len != 0)
      return false;
    total += iov[i].iov_len;
    if (total > 0x40000000u)
      return false;
  }
  return true;
}
} // namespace

LLVM_LIBC_FUNCTION(ssize_t, pwritev, (int fd, const struct iovec *iov, int iovcnt, off_t offset)) {

  if (!iov_ok(iov, iovcnt) || offset < 0) {
    libc_errno = EINVAL;
    return -1;
  }
  size_t done = 0;
  for (int i = 0; i < iovcnt; ++i) {
    if (iov[i].iov_len == 0)
      continue;
    wince::IoResult r = wince::fd_pwrite(fd, iov[i].iov_base, iov[i].iov_len,
                                         offset + static_cast<off_t>(done));
    if (r.error != 0) {
      if (done > 0)
        break;
      libc_errno = r.error;
      return -1;
    }
    done += r.value;
    if (r.value < iov[i].iov_len)
      break;
  }
  return static_cast<ssize_t>(done);
}

} // namespace LIBC_NAMESPACE_DECL
