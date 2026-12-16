//===-- WinCE implementation of getexecname -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Module path from GetModuleFileNameW, as a '/'-separated UTF-8
// string in static storage (Solaris-style contract; Rust std
// current_exe reads it).  nullptr + errno on failure.

#include "src/unistd/getexecname.h"

#include "src/__support/OSUtil/wince/process.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(const char *, getexecname, ()) {
  int error = 0;
  const char *path = wince::proc_executable_path(&error);
  if (path == nullptr)
    libc_errno = error;
  return path;
}

} // namespace LIBC_NAMESPACE_DECL
