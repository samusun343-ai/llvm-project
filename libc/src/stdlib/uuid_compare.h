//===-- Implementation header for uuid_compare ----------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_STDLIB_UUID_COMPARE_H
#define LLVM_LIBC_SRC_STDLIB_UUID_COMPARE_H

#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {

int uuid_compare(const unsigned char *uu1, const unsigned char *uu2);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_STDLIB_UUID_COMPARE_H
