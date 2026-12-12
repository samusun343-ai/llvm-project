//===-- WinCE implementation of aligned_alloc -------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/stdlib/aligned_alloc.h"

#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/libc_errno.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

#include <stddef.h>

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(void *, aligned_alloc, (size_t alignment, size_t size)) {
  if (alignment == 0 || (alignment & (alignment - 1)) != 0 ||
      alignment > 4096) {
    libc_errno = EINVAL;
    return nullptr;
  }
  void *ptr = wince::heap_alloc_aligned(alignment, size);
  if (ptr == nullptr)
    libc_errno = ENOMEM;
  return ptr;
}

} // namespace LIBC_NAMESPACE_DECL
