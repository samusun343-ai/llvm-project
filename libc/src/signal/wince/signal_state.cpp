//===-- WinCE synchronous signal state -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/signal/wince/signal_state.h"

#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {

SignalHandler signal_handlers[NSIG];
int signal_flags[NSIG];

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
