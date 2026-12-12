//===-- WinCE implementation of _setjmp -----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/setjmp/_setjmp.h"

#include "src/setjmp/setjmp_impl.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

[[gnu::returns_twice]] LLVM_LIBC_FUNCTION(int, _setjmp, (jmp_buf env)) {
  return LIBC_NAMESPACE::setjmp(env);
}

} // namespace LIBC_NAMESPACE_DECL
