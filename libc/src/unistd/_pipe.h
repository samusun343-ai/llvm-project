//===-- Implementation header for _pipe -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_UNISTD__PIPE_H
#define LLVM_LIBC_SRC_UNISTD__PIPE_H

#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

// MSVC name for pipe (declared in the sysroot <io.h> extension);
// WinCE only, backed by the loopback socketpair like pipe().
int _pipe(int pipefd[2], unsigned int psize, int mode);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_UNISTD__PIPE_H
