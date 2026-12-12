//===-- WinCE implementation of _getcwd -----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/unistd/_getcwd.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(char *, _getcwd, (char *buf, int maxlen)) {
  const char *cwd = wince::cwd();
  size_t len = 0;
  while (cwd[len] != '\0')
    ++len;
  if (buf == nullptr) {
    buf = static_cast<char *>(wince::heap_alloc(len + 1));
    if (buf == nullptr) {
      libc_errno = ENOMEM;
      return nullptr;
    }
  } else if (maxlen <= 0 || static_cast<size_t>(maxlen) < len + 1) {
    libc_errno = ERANGE;
    return nullptr;
  }
  for (size_t i = 0; i <= len; ++i)
    buf[i] = cwd[i];
  return buf;
}

} // namespace LIBC_NAMESPACE_DECL
