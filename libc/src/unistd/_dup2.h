//===-- Implementation header for _dup2 -----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_UNISTD__DUP2_H
#define LLVM_LIBC_SRC_UNISTD__DUP2_H

#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {

int _dup2(int oldfd, int newfd);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_UNISTD__DUP2_H
