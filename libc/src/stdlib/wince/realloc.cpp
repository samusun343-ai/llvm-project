//===-- WinCE implementation of realloc -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/stdlib/realloc.h"

#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/libc_errno.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

#include <stddef.h>

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(void *, realloc, (void *ptr, size_t size)) {
  void *fresh = wince::heap_realloc(ptr, size);
  if (fresh == nullptr && size != 0)
    libc_errno = ENOMEM;
  return fresh;
}

} // namespace LIBC_NAMESPACE_DECL
