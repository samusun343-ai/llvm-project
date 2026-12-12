//===-- WinCE implementation of tmpfile -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L3: the name is unlinked as soon as the file is open; the
// fd layer's trash emulation keeps the fd usable and deletes the
// file for real on last close, as POSIX tmpfile requires.  (Stage
// L2 kept the name visible until close.)

#include "src/stdio/tmpfile.h"

#include "hdr/errno_macros.h"
#include "hdr/stdio_macros.h" // L_tmpnam
#include "src/__support/File/file.h"
#include "src/__support/File/wince/file.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/stdio/tmpnam.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(::FILE *, tmpfile, ()) {
  for (int attempt = 0; attempt < 100; ++attempt) {
    char name[L_tmpnam];
    tmpnam(name);
    auto result = openfile(name, "w+bx");
    if (!result.has_value()) {
      if (result.error() == EEXIST)
        continue;
      libc_errno = result.error();
      return nullptr;
    }
    int error = 0;
    char *resolved = wince::resolve_path(name, &error);
    int rc = resolved != nullptr ? wince::unlink_resolved(resolved) : error;
    wince::heap_free(resolved);
    if (rc != 0) {
      result.value()->close();
      libc_errno = rc;
      return nullptr;
    }
    return reinterpret_cast<::FILE *>(result.value());
  }
  libc_errno = EEXIST;
  return nullptr;
}

} // namespace LIBC_NAMESPACE_DECL
