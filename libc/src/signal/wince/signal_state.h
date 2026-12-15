//===-- WinCE synchronous signal state -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// WinCE has no POSIX signal delivery.  signal() records a handler
// and raise() invokes it synchronously in the calling thread; the
// default action for fatal signals terminates the process.  Nothing
// is ever delivered asynchronously, so e.g. a SIGINT handler
// installed by an interpreter only runs if the program itself calls
// raise(SIGINT).  Ported from libc-min/src/exit.c
// (design/libc-migration.md stage L2).

#ifndef LLVM_LIBC_SRC_SIGNAL_WINCE_SIGNAL_STATE_H
#define LLVM_LIBC_SRC_SIGNAL_WINCE_SIGNAL_STATE_H

#include "hdr/signal_macros.h"
#include "hdr/types/sigset_t.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {

using SignalHandler = void (*)(int);

// Handler/flags table, indexed by signal number (1..NSIG-1).
// Zero-initialised, i.e. SIG_DFL everywhere.
extern SignalHandler signal_handlers[NSIG];
extern int signal_flags[NSIG];
// sa_mask per signal, applied while its handler runs.
extern sigset_t signal_sa_masks[NSIG];

inline bool signal_valid(int sig) { return sig > 0 && sig < NSIG; }
inline bool signal_catchable(int sig) {
  return signal_valid(sig) && sig != SIGKILL && sig != SIGSTOP;
}

// Per-thread blocked mask and pending set for the synchronous model:
// raise() of a blocked signal records it pending instead of running
// the handler, and sigprocmask/pthread_sigmask deliver pending
// signals that become unblocked, in the calling thread.
extern thread_local sigset_t signal_mask;
extern thread_local sigset_t signal_pending;

inline bool sigset_contains(const sigset_t &set, int sig) {
  return (set.__signals[(sig - 1) / 32] & (1ul << ((sig - 1) % 32))) != 0;
}
inline void sigset_add(sigset_t &set, int sig) {
  set.__signals[(sig - 1) / 32] |= 1ul << ((sig - 1) % 32);
}
inline void sigset_remove(sigset_t &set, int sig) {
  set.__signals[(sig - 1) / 32] &= ~(1ul << ((sig - 1) % 32));
}

// Deliver one signal now (handler/default action), honouring the
// blocked mask.  This is raise()'s body; sigprocmask reuses it for
// pending delivery.
int signal_raise(int sig);

// Shared sigprocmask/pthread_sigmask body.  Returns 0 or EINVAL.
int signal_mask_update(int how, const sigset_t *set, sigset_t *oldset);

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_SIGNAL_WINCE_SIGNAL_STATE_H
