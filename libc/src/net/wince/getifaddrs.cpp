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
  if (count <= 0) {
    wince::ext::freeifaddrs_impl(list);
    *ifap = nullptr;
    return 0;
  }
  // One block: count ifaddrs nodes, then 3 sockaddr_in per node
  // (addr/netmask/broadaddr), then the name strings.  The
  // IfAddr block is released here; freeifaddrs frees the block.
  size_t bytes = sizeof(struct ifaddrs) * count +
                 sizeof(struct sockaddr_in) * 3 * count + 16 * count;
  auto *head = static_cast<struct ifaddrs *>(wince::heap_alloc(bytes));
  if (head == nullptr) {
    wince::ext::freeifaddrs_impl(list);
    libc_errno = ENOMEM;
    return -1;
  }
  __builtin_memset(head, 0, bytes);
  auto *addrs = reinterpret_cast<struct sockaddr_in *>(head + count);
  char *names = reinterpret_cast<char *>(addrs + 3 * count);
  for (int i = 0; i < count; ++i) {
    struct ifaddrs &node = head[i];
    node.ifa_next = i + 1 < count ? &head[i + 1] : nullptr;
    node.ifa_name = names + 16 * i;
    __builtin_memcpy(node.ifa_name, list[i].name, 16);
    node.ifa_flags = list[i].flags;
    struct sockaddr_in *triple = &addrs[3 * i];
    triple[0].sin_family = 2; // AF_INET
    triple[0].sin_addr.s_addr = list[i].addr;
    triple[1].sin_family = 2;
    triple[1].sin_addr.s_addr = list[i].netmask;
    triple[2].sin_family = 2;
    triple[2].sin_addr.s_addr = list[i].broadaddr;
    node.ifa_addr = reinterpret_cast<struct sockaddr *>(&triple[0]);
    node.ifa_netmask = reinterpret_cast<struct sockaddr *>(&triple[1]);
    node.ifa_broadaddr = reinterpret_cast<struct sockaddr *>(&triple[2]);
  }
  wince::ext::freeifaddrs_impl(list);
  *ifap = head;
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
