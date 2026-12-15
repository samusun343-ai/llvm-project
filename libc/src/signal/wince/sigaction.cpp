//===-- WinCE implementation of sigaction ----------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Over the same synchronous handler table as signal().  sa_mask,
// SA_NODEFER, SA_RESETHAND and SA_SIGINFO are honoured by raise();
// querying SIGKILL/SIGSTOP succeeds, installing a handler for them
// fails with EINVAL.

#include "src/signal/sigaction.h"

#include "hdr/errno_macros.h"
#include "hdr/signal_macros.h"
#include "hdr/types/sigset_t.h"
#include "hdr/types/struct_sigaction.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/signal/wince/signal_state.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, sigaction,
                   (int sig, const struct sigaction *__restrict act,
                    struct sigaction *__restrict oldact)) {
  if (!wince::signal_valid(sig) ||
      (act != nullptr && !wince::signal_catchable(sig))) {
    libc_errno = EINVAL;
    return -1;
  }
  if (oldact != nullptr) {
    oldact->sa_handler = wince::signal_handlers[sig];
    oldact->sa_mask = wince::signal_sa_masks[sig];
    oldact->sa_flags = wince::signal_flags[sig];
  }
  if (act != nullptr) {
    wince::signal_handlers[sig] = act->sa_handler;
    wince::signal_sa_masks[sig] = act->sa_mask;
    wince::signal_flags[sig] = act->sa_flags;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
