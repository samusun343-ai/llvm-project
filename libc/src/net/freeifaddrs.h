//===-- Implementation header for freeifaddrs ------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_NET_FREEIFADDRS_H
#define LLVM_LIBC_SRC_NET_FREEIFADDRS_H

#include "src/__support/OSUtil/wince/heap.h"
#include "hdr/types/struct_ifaddrs.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

void freeifaddrs(struct ifaddrs *ifa);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_NET_FREEIFADDRS_H
