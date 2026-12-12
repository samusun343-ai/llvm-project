//===-- WinCE implementation of mmap -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L3 (design/libc-migration.md): thin entrypoint over the
// WinCE OS layer (src/__support/OSUtil/wince/), which carries the
// libc-min file.c/posix.c semantics.

#include "src/sys/mman/mmap.h"

#include "src/__support/OSUtil/wince/posix.h"
#include <stdint.h>
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(void *, mmap, (void *addr, size_t size, int prot, int flags, int fd, off_t offset)) {
  auto result = wince::mmap_impl(addr, size, prot, flags, fd, offset);
  if (!result.has_value()) {
    libc_errno = result.error();
    return reinterpret_cast<void *>(static_cast<intptr_t>(-1));
  }
  return result.value();
}

} // namespace LIBC_NAMESPACE_DECL
