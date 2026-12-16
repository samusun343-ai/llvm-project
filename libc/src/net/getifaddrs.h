//===-- Implementation header for getifaddrs ------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_NET_GETIFADDRS_H
#define LLVM_LIBC_SRC_NET_GETIFADDRS_H

#include "src/__support/OSUtil/wince/ext.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "hdr/types/struct_ifaddrs.h"
#include "hdr/types/struct_sockaddr_in.h"
#include "hdr/types/struct_sockaddr.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

int getifaddrs(struct ifaddrs **ifap);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_NET_GETIFADDRS_H
