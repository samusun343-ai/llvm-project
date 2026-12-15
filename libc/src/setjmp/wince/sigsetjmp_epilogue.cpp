//===-- WinCE sigsetjmp epilogue -------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The synchronous signal mask (src/signal/wince) is saved on the
// first return and restored on the siglongjmp return, mirroring
// the Linux epilogue.

#include "src/setjmp/sigsetjmp_epilogue.h"

#include "hdr/signal_macros.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"
#include "src/signal/wince/signal_state.h"

namespace LIBC_NAMESPACE_DECL {

[[gnu::returns_twice]] int sigsetjmp_epilogue(sigjmp_buf buffer,
                                              int retval) {
  if (retval == 0)
    wince::signal_mask_update(0, nullptr, &buffer->sigmask);
  else
    wince::signal_mask_update(SIG_SETMASK, &buffer->sigmask, nullptr);
  return retval;
}

} // namespace LIBC_NAMESPACE_DECL
