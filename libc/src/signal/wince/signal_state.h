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
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {

using SignalHandler = void (*)(int);

// Handler/flags table, indexed by signal number (1..NSIG-1).
// Zero-initialised, i.e. SIG_DFL everywhere.
extern SignalHandler signal_handlers[NSIG];
extern int signal_flags[NSIG];

inline bool signal_valid(int sig) { return sig > 0 && sig < NSIG; }
inline bool signal_catchable(int sig) {
  return signal_valid(sig) && sig != SIGKILL && sig != SIGSTOP;
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_SIGNAL_WINCE_SIGNAL_STATE_H
