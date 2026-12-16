//===-- WinCE implementation of scandir -------------------------*- C++ -*-===//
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

#include "src/dirent/scandir.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/struct_dirent.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, scandir, (const char *path, struct dirent ***namelist, int (*filter)(const struct dirent *), int (*compar)(const struct dirent **, const struct dirent **))) {
void **list = nullptr;
  int count = 0;
  int rc = wince::ext::scandir_impl(
      path, reinterpret_cast<int (*)(const void *)>(filter),
      reinterpret_cast<int (*)(const void *, const void *)>(compar), &list,
      &count);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  *namelist = reinterpret_cast<struct dirent **>(list);
  return count;
}

} // namespace LIBC_NAMESPACE_DECL
