//===-- Implementation header for faccessat2 ------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_UNISTD_FACCESSAT2_H
#define LLVM_LIBC_SRC_UNISTD_FACCESSAT2_H

#include "src/__support/OSUtil/wince/ext.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

int faccessat2(int dirfd, const char *path, int mode, int flags);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_UNISTD_FACCESSAT2_H
