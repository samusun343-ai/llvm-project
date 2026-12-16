//===-- WinCE implementation of getifaddrs -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX extension surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/ext.cpp), which carries the
// emulation semantics and their stated limits.

#include "src/net/getifaddrs.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "hdr/types/struct_ifaddrs.h"
#include "hdr/types/struct_sockaddr_in.h"
#include "hdr/types/struct_sockaddr.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, getifaddrs, (struct ifaddrs **ifap)) {
wince::ext::IfAddr *list = nullptr;
  int count = 0;
  int rc = wince::ext::getifaddrs_impl(&list, &count);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  auto *head = static_cast<struct ifaddrs *>(
      wince::heap_alloc(sizeof(struct ifaddrs)));
  if (head == nullptr) {
    wince::ext::freeifaddrs_impl(list);
    libc_errno = ENOMEM;
    return -1;
  }
  __builtin_memset(head, 0, sizeof(*head));
  head->ifa_name = list[0].name;
  head->ifa_flags = list[0].flags;
  auto *addr = static_cast<struct sockaddr_in *>(
      wince::heap_alloc(sizeof(struct sockaddr_in) * 2));
  __builtin_memset(addr, 0, sizeof(struct sockaddr_in) * 2);
  addr[0].sin_family = 2; // AF_INET
  addr[0].sin_addr.s_addr = list[0].addr;
  addr[1].sin_family = 2;
  addr[1].sin_addr.s_addr = list[0].netmask;
  head->ifa_addr = reinterpret_cast<struct sockaddr *>(&addr[0]);
  head->ifa_netmask = reinterpret_cast<struct sockaddr *>(&addr[1]);
  head->ifa_next = nullptr;
  // The IfAddr block is intentionally leaked into the result;
  // freeifaddrs releases it through the name pointer offset.
  *ifap = head;
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
