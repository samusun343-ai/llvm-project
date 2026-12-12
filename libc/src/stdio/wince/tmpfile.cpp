//===-- WinCE implementation of tmpfile ------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The file cannot be unlinked while open yet (that emulation is
// stage L3), so the name is removed when the stream is closed
// instead.  Until then the name is visible in the directory,
// unlike a POSIX tmpfile.

#include "src/stdio/tmpfile.h"

#include "hdr/errno_macros.h"
#include "hdr/stdio_macros.h" // L_tmpnam
#include "src/__support/File/file.h"
#include "src/__support/File/wince/file.h"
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
    int rc = set_delete_on_close(result.value(), name);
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
