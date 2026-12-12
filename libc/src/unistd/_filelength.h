//===-- Implementation header for _filelength -----------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_UNISTD__FILELENGTH_H
#define LLVM_LIBC_SRC_UNISTD__FILELENGTH_H

#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {

long _filelength(int fd);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_UNISTD__FILELENGTH_H
