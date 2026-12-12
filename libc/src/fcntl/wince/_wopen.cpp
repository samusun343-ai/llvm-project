//===-- WinCE implementation of _wopen ------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/fcntl/_wopen.h"

#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, _wopen, (const wchar_t *path, int flags, ...)) {
  if (path == nullptr) {
    libc_errno = EINVAL;
    return -1;
  }
  const uint16_t *wide = reinterpret_cast<const uint16_t *>(path);
  size_t cap = ::__wince_utf16_to_utf8_len(wide) + 1;
  char *utf8 = static_cast<char *>(wince::heap_alloc(cap));
  if (utf8 == nullptr) {
    libc_errno = ENOMEM;
    return -1;
  }
  ::__wince_utf16_to_utf8(utf8, cap, wide);
  // Wide paths from Windows-style code use '\\' separators; the fd
  // layer resolves '/' (and treats '\\' as a name character).
  for (char *p = utf8; *p; ++p)
    if (*p == '\\')
      *p = '/';
  auto result = wince::fd_open_flags(wince::AT_FDCWD_VALUE, utf8, flags);
  wince::heap_free(utf8);
  if (!result.has_value()) {
    libc_errno = result.error();
    return -1;
  }
  return result.value();
}

} // namespace LIBC_NAMESPACE_DECL
