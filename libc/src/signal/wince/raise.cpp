//===-- WinCE implementation of raise --------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/signal/raise.h"

#include "hdr/errno_macros.h"
#include "hdr/signal_macros.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/signal/wince/signal_state.h"
#include "src/stdlib/abort_utils.h"

extern "C" [[noreturn]] void __wince_exit_process(int code);

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, raise, (int sig)) {
  if (!wince::signal_valid(sig)) {
    libc_errno = EINVAL;
    return -1;
  }
  wince::SignalHandler handler = wince::signal_handlers[sig];
  if (handler == SIG_IGN)
    return 0;
  if (handler != SIG_DFL) {
    // Keep the handler installed (BSD semantics), which is what
    // interpreter SIGINT hooks want, unless SA_RESETHAND was set.
    if ((wince::signal_flags[sig] & SA_RESETHAND) != 0) {
      wince::signal_handlers[sig] = SIG_DFL;
      wince::signal_flags[sig] = 0;
    }
    handler(sig);
    return 0;
  }
  switch (sig) {
  case SIGCHLD:
  case SIGURG:
  case SIGWINCH:
  case SIGCONT:
    return 0; // Default action is to ignore.
  case SIGABRT:
    abort_utils::abort();
  default:
    ::RaiseException(0xE0000000u + static_cast<wince::DWORD>(sig), 0, 0,
                     nullptr);
    __wince_exit_process(128 + sig);
  }
}

} // namespace LIBC_NAMESPACE_DECL
