//===-- WinCE implementation of cfsetispeed -------------------------*- C++ -*-===//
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

#include "src/termios/cfsetispeed.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "hdr/types/speed_t.h"
#include "hdr/types/struct_termios.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, cfsetispeed, (struct termios *termios_p, speed_t speed)) {
if (termios_p == nullptr) {
    libc_errno = EINVAL;
    return -1;
  }
  termios_p->c_ispeed = speed;
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
