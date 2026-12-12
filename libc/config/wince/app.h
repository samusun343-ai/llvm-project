//===-- Classes to capture properties of WinCE applications -----*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_CONFIG_WINCE_APP_H
#define LLVM_LIBC_CONFIG_WINCE_APP_H

#include "hdr/stdint_proxy.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

// Data structure which captures properties of a WinCE application.
// WinCE has no environment block and no ELF TLS image; the only
// property libc needs is the (always null) startup environment
// pointer, so getenv/setenv start from an empty table.
struct AppProperties {
  uintptr_t *env_ptr;
};

[[gnu::weak]] extern AppProperties app;

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_CONFIG_WINCE_APP_H
