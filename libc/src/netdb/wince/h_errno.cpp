//===-- WinCE implementation of h_errno -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L5 (design/libc-migration.md): thin entrypoint over the
// WinCE socket layer (src/__support/OSUtil/wince/socket.cpp),
// which carries the libc-min socket.c semantics over ws2.dll.


#include "src/netdb/h_errno.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

// In its own entrypoint object so that referencing h_errno alone
// does not pull the socket layer (or a ws2 import) into a program;
// the socket layer writes it through this symbol.
LLVM_LIBC_VARIABLE(int, h_errno) = 0;

} // namespace LIBC_NAMESPACE_DECL
