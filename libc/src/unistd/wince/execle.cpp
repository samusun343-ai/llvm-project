//===-- WinCE implementation of execle -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX extension surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/ext.cpp), which carries the
// emulation semantics and their stated limits.  Same shape as
// execl, except the environment is the char *const envp[] that
// follows the NULL terminating the argument list (Emulated, like
// the rest of the exec family: spawn + exit, no pid retention).

#include "src/unistd/execle.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"

#include "src/__support/OSUtil/wince/heap.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, execle, (const char *path, const char *arg, ...)) {
  // Collect the NULL-terminated argument list (bounded, as execl).
  char *argv[65];
  int argc = 0;
  argv[argc++] = const_cast<char *>(arg);
  __builtin_va_list ap;
  __builtin_va_start(ap, arg);
  bool terminated = false;
  while (argc < 64) {
    char *next = __builtin_va_arg(ap, char *);
    if (next == nullptr) {
      terminated = true;
      break;
    }
    argv[argc++] = next;
  }
  if (!terminated) {
    // The envp slot sits after the NULL; without seeing it inside
    // the bound its position is unknowable, so fail honestly
    // instead of exec'ing with a guessed environment.
    __builtin_va_end(ap);
    libc_errno = E2BIG;
    return -1;
  }
  char *const *envp = __builtin_va_arg(ap, char *const *);
  __builtin_va_end(ap);
  argv[argc] = nullptr;
  int rc = wince::ext::execve_impl(path, argv, envp);
  libc_errno = rc;
  return -1;
}

} // namespace LIBC_NAMESPACE_DECL
