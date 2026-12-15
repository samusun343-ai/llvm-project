//===-- WinCE implementation of madvise -------------------------*- C++ -*-===//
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

#include "src/sys/mman/madvise.h"

#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, madvise, (void *addr, size_t size, int advice)) {
  (void)advice; // advice itself is ignored on WinCE
  if (size == 0)
    return 0;
  // The range must be committed memory, as on Linux (ENOMEM).
  uintptr_t start = reinterpret_cast<uintptr_t>(addr);
  if (start == 0 || start + size < start) {
    libc_errno = ENOMEM;
    return -1;
  }
  uintptr_t end = start + size;
  while (start < end) {
    wince::MEMORY_BASIC_INFORMATION info;
    if (::VirtualQuery(reinterpret_cast<const void *>(start), &info,
                       sizeof(info)) == 0 ||
        info.state != wince::MEM_COMMIT) {
      libc_errno = ENOMEM;
      return -1;
    }
    uintptr_t region_end =
        reinterpret_cast<uintptr_t>(info.base_address) + info.region_size;
    if (region_end <= start) {
      libc_errno = ENOMEM;
      return -1;
    }
    start = region_end;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
