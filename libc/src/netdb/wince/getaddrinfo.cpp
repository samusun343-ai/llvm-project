//===-- WinCE implementation of getaddrinfo -------------------------*- C++ -*-===//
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


#include "src/netdb/getaddrinfo.h"

#include "src/__support/OSUtil/wince/socket.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, getaddrinfo, (const char *__restrict node, const char *__restrict service, const struct addrinfo *__restrict hints, struct addrinfo **__restrict res)) {
  return wince::sock_getaddrinfo(node, service, hints, res);
}

} // namespace LIBC_NAMESPACE_DECL
