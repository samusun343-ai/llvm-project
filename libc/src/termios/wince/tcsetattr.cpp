//===-- WinCE implementation of tcsetattr -------------------------*- C++ -*-===//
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

#include "src/termios/tcsetattr.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/struct_termios.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, tcsetattr, (int fd, int action, const struct termios *termios_p)) {
if (termios_p == nullptr) {
    libc_errno = EINVAL;
    return -1;
  }
  wince::ext::TermiosState state;
  state.iflag = termios_p->c_iflag;
  state.oflag = termios_p->c_oflag;
  state.cflag = termios_p->c_cflag;
  state.lflag = termios_p->c_lflag;
  state.line = termios_p->c_line;
  __builtin_memcpy(state.cc, termios_p->c_cc, sizeof(state.cc));
  state.ispeed = termios_p->c_ispeed;
  state.ospeed = termios_p->c_ospeed;
  int rc = wince::ext::tcsetattr_impl(fd, action, &state);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
