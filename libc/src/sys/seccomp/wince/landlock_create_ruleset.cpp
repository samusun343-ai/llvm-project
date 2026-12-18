//===-- WinCE implementation of landlock_create_ruleset -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX completion surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/posix2_*.cpp), which carries
// the emulation semantics and their stated limits (posix2.h).

#include "src/sys/seccomp/landlock_create_ruleset.h"
#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/posix2.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, landlock_create_ruleset,
                   (const struct landlock_ruleset_attr *attr, unsigned size,
                    unsigned flags)) {
  int fd = wince::posix2::landlock_create_ruleset_impl(attr, size, flags);
  if (fd < 0)
    libc_errno = -fd;
  return fd;
}

} // namespace LIBC_NAMESPACE_DECL
