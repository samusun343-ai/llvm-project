//===-- Implementation header for setgroups ------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_UNISTD_SETGROUPS_H
#define LLVM_LIBC_SRC_UNISTD_SETGROUPS_H

#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/gid_t.h"
#include "hdr/types/size_t.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

int setgroups(size_t size, const gid_t *list);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_UNISTD_SETGROUPS_H
