//===-- Implementation header for _lseek ----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_UNISTD__LSEEK_H
#define LLVM_LIBC_SRC_UNISTD__LSEEK_H

#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {

long _lseek(int fd, long offset, int whence);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_UNISTD__LSEEK_H
