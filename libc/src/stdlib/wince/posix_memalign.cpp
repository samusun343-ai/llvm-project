//===-- WinCE implementation of posix_memalign ----------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdlib/posix_memalign.h"

#include "src/__support/OSUtil/wince/heap.h"
#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, posix_memalign,
                   (void **memptr, size_t alignment, size_t size)) {
  if (alignment < sizeof(void *) || (alignment & (alignment - 1)) != 0)
    return EINVAL;
  void *ptr = wince::heap_alloc_aligned(alignment, size);
  if (ptr == nullptr)
    return ENOMEM;
  *memptr = ptr;
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
