//===-- WinCE sigsetjmp epilogue -------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// No asynchronous signal delivery exists on WinCE, so there is no
// signal mask to save or restore: sigsetjmp/siglongjmp are the same
// operations as setjmp/longjmp (the libc-min semantics).

#include "src/setjmp/sigsetjmp_epilogue.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

[[gnu::returns_twice]] int sigsetjmp_epilogue(
    [[maybe_unused]] sigjmp_buf buffer, int retval) {
  return retval;
}

} // namespace LIBC_NAMESPACE_DECL
