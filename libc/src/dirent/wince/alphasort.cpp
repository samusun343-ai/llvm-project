//===-- WinCE implementation of alphasort -------------------------*- C++ -*-===//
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

#include "src/dirent/alphasort.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "hdr/types/struct_dirent.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, alphasort, (const struct dirent **a, const struct dirent **b)) {
const char *x = (*a)->d_name;
  const char *y = (*b)->d_name;
  while (*x != '\0' && *x == *y) {
    ++x;
    ++y;
  }
  return static_cast<unsigned char>(*x) - static_cast<unsigned char>(*y);
}

} // namespace LIBC_NAMESPACE_DECL
