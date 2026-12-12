//===-- WinCE implementation of calloc --------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/stdlib/calloc.h"

#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/libc_errno.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"
#include "src/string/memory_utils/inline_memset.h"

#include <stddef.h>

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(void *, calloc, (size_t num, size_t size)) {
  if (size != 0 && num > static_cast<size_t>(-1) / size) {
    libc_errno = ENOMEM;
    return nullptr;
  }
  size_t total = num * size;
  void *ptr = wince::heap_alloc(total != 0 ? total : 1);
  if (ptr == nullptr) {
    libc_errno = ENOMEM;
    return nullptr;
  }
  inline_memset(ptr, 0, total);
  return ptr;
}

} // namespace LIBC_NAMESPACE_DECL
