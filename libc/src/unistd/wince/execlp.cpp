//===-- WinCE implementation of execlp -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX extension surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/ext.cpp), which carries the
// emulation semantics and their stated limits.

#include "src/unistd/execlp.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"

#include "src/__support/OSUtil/wince/heap.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, execlp, (const char *path, const char *arg, ...)) {
  // Collect the NULL-terminated argument list (bounded).
  char *argv[65];
  int argc = 0;
  argv[argc++] = const_cast<char *>(arg);
  __builtin_va_list ap;
  __builtin_va_start(ap, arg);
  while (argc < 64) {
    char *next = __builtin_va_arg(ap, char *);
    if (next == nullptr)
      break;
    argv[argc++] = next;
  }
  __builtin_va_end(ap);
  argv[argc] = nullptr;
  extern char **environ;
  int rc = wince::ext::execvp_impl(path, argv, environ);
  libc_errno = rc;
  return -1;
}

} // namespace LIBC_NAMESPACE_DECL
