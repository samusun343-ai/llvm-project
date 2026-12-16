//===-- WinCE implementation of inotify_add_watch -------------------------*- C++ -*-===//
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

#include "src/sys/inotify/inotify_add_watch.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, inotify_add_watch, (int fd, const char *path, uint32_t mask)) {
int wd = 0;
  int rc = wince::ext::inotify_add_watch_impl(fd, path, mask, &wd);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return wd;
}

} // namespace LIBC_NAMESPACE_DECL
