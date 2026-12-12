//===-- WinCE implementation of mkstemp -------------------------*- C++ -*-===//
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

#include "src/stdlib/mkstemp.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/posix.h"
#include "hdr/errno_macros.h"
#include <stddef.h>
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, mkstemp, (char *tmpl)) {

  if (tmpl == nullptr) {
    libc_errno = EINVAL;
    return -1;
  }
  size_t len = 0;
  while (tmpl[len] != '\0')
    ++len;
  if (len < 6 || tmpl[len - 6] != 'X' || tmpl[len - 5] != 'X' ||
      tmpl[len - 4] != 'X' || tmpl[len - 3] != 'X' || tmpl[len - 2] != 'X' ||
      tmpl[len - 1] != 'X') {
    libc_errno = EINVAL;
    return -1;
  }
  static const char letters[] =
      "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  for (int attempt = 0; attempt < 100; ++attempt) {
    unsigned char bytes[6];
    int rc = wince::get_entropy(bytes, sizeof(bytes));
    if (rc != 0) {
      libc_errno = rc;
      return -1;
    }
    for (int i = 0; i < 6; ++i)
      tmpl[len - 6 + i] = letters[bytes[i] % 62];
    auto fd = wince::fd_open_flags(
        wince::AT_FDCWD_VALUE, tmpl,
        wince::O_RDWR_V | wince::O_CREAT_V | wince::O_EXCL_V);
    if (fd.has_value())
      return fd.value();
    if (fd.error() != EEXIST) {
      libc_errno = fd.error();
      return -1;
    }
  }
  libc_errno = EEXIST;
  return -1;
}

} // namespace LIBC_NAMESPACE_DECL
