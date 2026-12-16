//===-- WinCE implementation of readlinkat -------------------------*- C++ -*-===//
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

#include "src/unistd/readlinkat.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/ssize_t.h"
#include "hdr/types/size_t.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(ssize_t, readlinkat, (int dirfd, const char *path, char *buf, size_t len)) {
size_t done = 0;
  int rc = wince::ext::readlinkat_impl(dirfd, path, buf, len, &done);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return static_cast<ssize_t>(done);
}

} // namespace LIBC_NAMESPACE_DECL
