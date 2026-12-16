//===-- Implementation header for getpwnam ------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_UNISTD_GETPWNAM_H
#define LLVM_LIBC_SRC_UNISTD_GETPWNAM_H

#include "hdr/types/struct_passwd.h"
#include "src/unistd/getpwnam_r.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

struct passwd * getpwnam(const char *name);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_UNISTD_GETPWNAM_H
