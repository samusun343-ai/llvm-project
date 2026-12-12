//===-- Implementation header for _splitpath ------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_STDLIB__SPLITPATH_H
#define LLVM_LIBC_SRC_STDLIB__SPLITPATH_H

#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {

void _splitpath(const char *path, char *drive, char *dir, char *fname,
                char *ext);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_STDLIB__SPLITPATH_H
