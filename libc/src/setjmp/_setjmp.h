//===-- Implementation header for _setjmp ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_SETJMP__SETJMP_H
#define LLVM_LIBC_SRC_SETJMP__SETJMP_H

#include "hdr/types/jmp_buf.h"
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {

[[gnu::returns_twice]] int _setjmp(jmp_buf env);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_SETJMP__SETJMP_H
