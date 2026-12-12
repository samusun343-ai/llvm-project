/*===-- errno.c - errno storage and Win32 error translation -------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Phase 1b limitation, stated plainly: errno is one process-global
 * cell, so it is not thread-safe. The device exports TlsGetValue /
 * TlsSetValue but no TlsAlloc/TlsFree and no GetCurrentThreadId, so
 * there is currently no verified way to obtain per-thread storage or a
 * stable thread key. Phase 2b (pthread layer) revisits this once the
 * TLS slot mechanism is measured on device; __errno_location() keeps
 * the call sites unchanged either way.
 *
 *===----------------------------------------------------------------------===*/

#include "libc_internal.h"

static int errno_cell;

int *__errno_location(void) { return &errno_cell; }

int __wince_errno_from_win32(DWORD code) {
  switch (code) {
  case WINCE_ERROR_SUCCESS:
    return 0;
  case WINCE_ERROR_FILE_NOT_FOUND:
  case WINCE_ERROR_PATH_NOT_FOUND:
    return ENOENT;
  case WINCE_ERROR_ACCESS_DENIED:
    return EACCES;
  case WINCE_ERROR_INVALID_HANDLE:
    return EBADF;
  case WINCE_ERROR_NOT_ENOUGH_MEMORY:
  case WINCE_ERROR_OUT_OF_MEMORY:
    return ENOMEM;
  case WINCE_ERROR_INVALID_PARAMETER:
  case WINCE_ERROR_INVALID_NAME:
    return EINVAL;
  case WINCE_ERROR_ALREADY_EXISTS:
  case WINCE_ERROR_FILE_EXISTS:
    return EEXIST;
  case WINCE_ERROR_HANDLE_EOF:
    return EIO;
  case WINCE_ERROR_BROKEN_PIPE:
    return EPIPE;
  case WINCE_ERROR_DISK_FULL:
    return ENOSPC;
  case WINCE_ERROR_NOT_SUPPORTED:
    return ENOTSUP;
  case WINCE_ERROR_DIR_NOT_EMPTY:
    return ENOTEMPTY;
  default:
    return EIO;
  }
}

int __wince_set_errno_from_last_error(void) {
  errno_cell = __wince_errno_from_win32(GetLastError());
  return -1;
}
