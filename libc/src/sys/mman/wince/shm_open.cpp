//===-- WinCE implementation of shm_open -------------------------*- C++ -*-===//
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

#include "src/sys/mman/shm_open.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/mode_t.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, shm_open, (const char *name, int oflag, mode_t mode)) {
int fd = wince::ext::shm_open_impl(name, oflag, mode);
  if (fd < 0)
    libc_errno = -fd;
  return fd;
}

} // namespace LIBC_NAMESPACE_DECL
