//===-- WinCE implementation of openpty -------------------------*- C++ -*-===//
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

#include "src/unistd/openpty.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/struct_termios.h"
#include "hdr/types/struct_winsize.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, openpty, (int *amaster, int *aslave, char *name, const struct termios *termp, const struct winsize *winp)) {
wince::ext::TermiosState state;
  const void *termios_ptr = nullptr;
  if (termp != nullptr) {
    state.iflag = termp->c_iflag;
    state.oflag = termp->c_oflag;
    state.cflag = termp->c_cflag;
    state.lflag = termp->c_lflag;
    state.line = termp->c_line;
    __builtin_memcpy(state.cc, termp->c_cc, sizeof(state.cc));
    state.ispeed = termp->c_ispeed;
    state.ospeed = termp->c_ospeed;
    termios_ptr = &state;
  }
  int rc = wince::ext::openpty_impl(amaster, aslave, name, termios_ptr, winp);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
