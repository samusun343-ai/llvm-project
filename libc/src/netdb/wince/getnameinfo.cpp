//===-- WinCE implementation of getnameinfo -------------------------*- C++ -*-===//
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


#include "src/netdb/getnameinfo.h"

#include "src/__support/OSUtil/wince/socket.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, getnameinfo, (const struct sockaddr *__restrict addr, socklen_t addrlen, char *__restrict host, socklen_t hostlen, char *__restrict serv, socklen_t servlen, int flags)) {
  return wince::sock_getnameinfo(addr, addrlen, host, hostlen, serv, servlen, flags);
}

} // namespace LIBC_NAMESPACE_DECL
