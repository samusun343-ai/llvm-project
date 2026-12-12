//===-- WinCE implementation of _filelengthi64 ----------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/unistd/_filelengthi64.h"

#include "src/__support/OSUtil/wince/posix.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(long long, _filelengthi64, (int fd)) {
  wince::StatResult st;
  int rc = wince::stat_fd(fd, &st);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return static_cast<long long>(st.size);
}

} // namespace LIBC_NAMESPACE_DECL
