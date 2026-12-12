//===-- WinCE implementation of sendto -------------------------*- C++ -*-===//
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


#include "src/sys/socket/sendto.h"

#include "src/__support/OSUtil/wince/socket.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(ssize_t, sendto, (int fd, const void *buf, size_t len, int flags, const struct sockaddr *addr, socklen_t addrlen)) {
  return wince::sock_sendto(fd, buf, len, flags, addr, addrlen);
}

} // namespace LIBC_NAMESPACE_DECL
