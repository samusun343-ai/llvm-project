//===-- WinCE implementation of if_freenameindex -------------------------*- C++ -*-===//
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

#include "src/net/if_freenameindex.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "hdr/types/struct_if_nameindex.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(void, if_freenameindex, (struct if_nameindex *ptr)) {
  wince::heap_free(ptr);
}

} // namespace LIBC_NAMESPACE_DECL
