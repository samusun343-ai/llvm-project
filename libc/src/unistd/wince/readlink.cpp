//===-- WinCE implementation of readlink -------------------------*- C++ -*-===//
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

#include "src/unistd/readlink.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/posix.h"
#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(ssize_t, readlink, (const char *__restrict path, char *__restrict, size_t)) {
  wince::StatResult st;
  int rc = wince::stat_at(wince::AT_FDCWD_VALUE, path, &st);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  libc_errno = EINVAL; // exists, but no symlinks exist
  return -1;
}

} // namespace LIBC_NAMESPACE_DECL
