//===-- WinCE implementation of dirfd -------------------------*- C++ -*-===//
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

#include "src/dirent/dirfd.h"

#include "src/__support/OSUtil/wince/posix.h"
#include "hdr/types/DIR.h"
#include "hdr/types/struct_dirent.h"
#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, dirfd, (::DIR *dir)) {
  if (dir == nullptr ||
      reinterpret_cast<wince::DirStream *>(dir)->fd < 0) {
    libc_errno = EINVAL;
    return -1;
  }
  return reinterpret_cast<wince::DirStream *>(dir)->fd;
}

} // namespace LIBC_NAMESPACE_DECL
