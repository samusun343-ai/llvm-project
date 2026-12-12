/*===-- errno.c - errno storage and Win32 error translation -------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Phase 2b: errno is a thread_local cell.  The WinCE target has no
 * native TLS (no TlsAlloc on the device, no PE TLS directory support
 * we can rely on), so clang lowers thread_local to emutls
 * (__emutls_get_address, compiler-rt).  Per-thread separation
 * therefore follows emutls registration: pthread_create's trampoline
 * registers the new thread's stack range before user code runs, the
 * main thread registers in __wince_libc_init, and a thread created
 * directly with CreateThread shares the default emutls context (and
 * thus one errno) with any other unregistered thread.  See
 * design/pthread.md.
 *
 * The cell is touched eagerly at thread start (pthread trampoline /
 * libc init) so its emutls slot is allocated while malloc still
 * works: malloc sets errno on failure, and if that first errno
 * access had to allocate the emutls slot through the failing malloc,
 * __errno_location would recurse.  With the slot pre-allocated, the
 * failure path is a plain array lookup.
 *
 *===----------------------------------------------------------------------===*/

#include "libc_internal.h"

static _Thread_local int errno_cell;

int *__errno_location(void) { return &errno_cell; }

int __wince_errno_from_win32(DWORD code) {
  switch (code) {
  case WINCE_ERROR_SUCCESS:
    return 0;
  case WINCE_ERROR_FILE_NOT_FOUND:
  case WINCE_ERROR_PATH_NOT_FOUND:
  case WINCE_ERROR_NO_MORE_FILES:
  case WINCE_ERROR_BAD_PATHNAME:
    return ENOENT;
  case WINCE_ERROR_ACCESS_DENIED:
    return EACCES;
  case WINCE_ERROR_WRITE_PROTECT:
    return EROFS;
  case WINCE_ERROR_SHARING_VIOLATION:
  case WINCE_ERROR_LOCK_VIOLATION:
    return EBUSY;
  case WINCE_ERROR_DIRECTORY:
    return ENOTDIR;
  case WINCE_ERROR_FILENAME_EXCED_RANGE:
    return ENAMETOOLONG;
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
