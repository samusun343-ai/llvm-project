//===-- Implementation header for _ltoa -----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_STDLIB__LTOA_H
#define LLVM_LIBC_SRC_STDLIB__LTOA_H

#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {

char *_ltoa(long value, char *buf, int radix);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_STDLIB__LTOA_H
