//===-- Implementation header for getgrnam ------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_UNISTD_GETGRNAM_H
#define LLVM_LIBC_SRC_UNISTD_GETGRNAM_H

#include "hdr/types/struct_group.h"
#include "src/unistd/getgrnam_r.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

struct group * getgrnam(const char *name);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_UNISTD_GETGRNAM_H
