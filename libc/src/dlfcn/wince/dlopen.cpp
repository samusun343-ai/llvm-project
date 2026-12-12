//===-- WinCE implementation of dlopen -------------------------*- C++ -*-===//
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

#include "src/dlfcn/dlopen.h"

#include "src/__support/OSUtil/wince/posix.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(void *, dlopen, (const char *filename, int flags)) {
  (void)flags; // eager, process-wide binding
  auto result = wince::dl_open(filename);
  if (!result.has_value())
    return nullptr;
  return result.value();
}

} // namespace LIBC_NAMESPACE_DECL
