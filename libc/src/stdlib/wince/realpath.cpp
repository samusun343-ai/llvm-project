//===-- WinCE implementation of realpath -------------------------*- C++ -*-===//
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

#include "src/stdlib/realpath.h"

#include "src/__support/OSUtil/wince/posix.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "hdr/errno_macros.h"
#include <stddef.h>
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(char *, realpath, (const char *__restrict path, char *__restrict resolved_path)) {
  auto result = wince::realpath_resolved(path);
  if (!result.has_value()) {
    libc_errno = result.error();
    return nullptr;
  }
  if (resolved_path == nullptr) {
    // Caller frees with free(): the heap backing is malloc's.
    return result.value();
  }
  size_t len = 0;
  while (result.value()[len] != '\0')
    ++len;
  if (len + 1 > 1024) { // PATH_MAX
    wince::heap_free(result.value());
    libc_errno = ENAMETOOLONG;
    return nullptr;
  }
  for (size_t i = 0; i <= len; ++i)
    resolved_path[i] = result.value()[i];
  wince::heap_free(result.value());
  return resolved_path;
}

} // namespace LIBC_NAMESPACE_DECL
