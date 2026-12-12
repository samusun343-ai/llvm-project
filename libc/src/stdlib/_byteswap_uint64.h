//===-- Implementation header for _byteswap_uint64 ------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_STDLIB__BYTESWAP_UINT64_H
#define LLVM_LIBC_SRC_STDLIB__BYTESWAP_UINT64_H

#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {

unsigned long long _byteswap_uint64(unsigned long long value);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_STDLIB__BYTESWAP_UINT64_H
