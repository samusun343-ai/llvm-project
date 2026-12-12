//===-- WinCE error translation ---------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Ported from libc-min/src/errno.c (the errno cell itself is LLVM
// libc's thread_local errno; only the translation table moves).
//
//===----------------------------------------------------------------------===//

#include "src/__support/OSUtil/wince/errno.h"

#include "hdr/errno_macros.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {

int errno_from_win32(DWORD code) {
  switch (code) {
  case ERROR_SUCCESS:
    return 0;
  case ERROR_FILE_NOT_FOUND:
  case ERROR_PATH_NOT_FOUND:
  case ERROR_NO_MORE_FILES:
  case ERROR_BAD_PATHNAME:
    return ENOENT;
  case ERROR_ACCESS_DENIED:
    return EACCES;
  case ERROR_WRITE_PROTECT:
    return EROFS;
  case ERROR_SHARING_VIOLATION:
  case ERROR_LOCK_VIOLATION:
    return EBUSY;
  case ERROR_DIRECTORY:
    return ENOTDIR;
  case ERROR_FILENAME_EXCED_RANGE:
    return ENAMETOOLONG;
  case ERROR_INVALID_HANDLE:
    return EBADF;
  case ERROR_NOT_ENOUGH_MEMORY:
  case ERROR_OUT_OF_MEMORY:
    return ENOMEM;
  case ERROR_INVALID_PARAMETER:
  case ERROR_INVALID_NAME:
    return EINVAL;
  case ERROR_ALREADY_EXISTS:
  case ERROR_FILE_EXISTS:
    return EEXIST;
  case ERROR_HANDLE_EOF:
    return EIO;
  case ERROR_BROKEN_PIPE:
    return EPIPE;
  case ERROR_DISK_FULL:
    return ENOSPC;
  case ERROR_NOT_SUPPORTED:
    return ENOTSUP;
  case ERROR_DIR_NOT_EMPTY:
    return ENOTEMPTY;
  default:
    return EIO;
  }
}

int last_errno() { return errno_from_win32(::GetLastError()); }

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
