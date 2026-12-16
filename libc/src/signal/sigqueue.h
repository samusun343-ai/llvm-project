//===-- Implementation header for sigqueue ------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_SIGNAL_SIGQUEUE_H
#define LLVM_LIBC_SRC_SIGNAL_SIGQUEUE_H

#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/pid_t.h"
#include "hdr/types/siginfo_t.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

int sigqueue(pid_t pid, int sig, const union sigval value);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_SIGNAL_SIGQUEUE_H
