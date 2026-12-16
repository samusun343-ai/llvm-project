//===-- Implementation header for openpty ------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_UNISTD_OPENPTY_H
#define LLVM_LIBC_SRC_UNISTD_OPENPTY_H

#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/struct_termios.h"
#include "hdr/types/struct_winsize.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

int openpty(int *amaster, int *aslave, char *name, const struct termios *termp, const struct winsize *winp);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_UNISTD_OPENPTY_H
