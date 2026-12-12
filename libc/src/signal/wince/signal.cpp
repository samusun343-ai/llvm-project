//===-- WinCE implementation of signal -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/signal/signal.h"

#include "hdr/errno_macros.h"
#include "hdr/signal_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/signal/wince/signal_state.h"

namespace LIBC_NAMESPACE_DECL {

// Our LLVM_LIBC_FUNCTION macro doesn't handle function pointer
// return types.
using signal_handler = void (*)(int);

LLVM_LIBC_FUNCTION(signal_handler, signal,
                   (int sig, signal_handler handler)) {
  if (!wince::signal_catchable(sig)) {
    libc_errno = EINVAL;
    return SIG_ERR;
  }
  wince::SignalHandler previous = wince::signal_handlers[sig];
  wince::signal_handlers[sig] = handler;
  wince::signal_flags[sig] = 0;
  return previous;
}

} // namespace LIBC_NAMESPACE_DECL
