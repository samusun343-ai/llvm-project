//===-- Implementation of inet_pton function ------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/arpa/inet/inet_pton.h"
#include "hdr/errno_macros.h"
#include "hdr/sys_socket_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/net/address.h"

#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, inet_pton,
                   (int af, const char *__restrict src,
                    void *__restrict dst)) {
  if (src == nullptr || dst == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  if (af == AF_INET)
    return net::ipv4_from_str(src, static_cast<uint8_t *>(dst)) ? 1 : 0;
  if (af == AF_INET6)
    return net::ipv6_from_str(src, static_cast<uint8_t *>(dst)) ? 1 : 0;
  libc_errno = EAFNOSUPPORT;
  return -1;
}

} // namespace LIBC_NAMESPACE_DECL
