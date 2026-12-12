//===-- WinCE implementation of pselect -------------------------*- C++ -*-===//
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


#include "src/sys/select/pselect.h"

#include "src/__support/OSUtil/wince/socket.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, pselect, (int nfds, fd_set *__restrict readfds, fd_set *__restrict writefds, fd_set *__restrict exceptfds, const struct timespec *__restrict timeout, const sigset_t *__restrict sigmask)) {
  return wince::sock_pselect(nfds, readfds, writefds, exceptfds, timeout, sigmask);
}

} // namespace LIBC_NAMESPACE_DECL
