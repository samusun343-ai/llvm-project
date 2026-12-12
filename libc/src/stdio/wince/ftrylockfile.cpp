//===-- WinCE implementation of ftrylockfile ------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdio/ftrylockfile.h"

#include "src/__support/File/file.h"
#include "hdr/types/FILE.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, ftrylockfile, (::FILE *stream)) {
  // Real try-lock on the File mutex (CRITICAL_SECTION backed):
  // 0 when the lock was taken (caller must funlockfile), nonzero
  // when another thread holds it.  Recursive for the owner, like
  // flockfile itself.
  return reinterpret_cast<LIBC_NAMESPACE::File *>(stream)->try_lock() ? 0 : 1;
}

} // namespace LIBC_NAMESPACE_DECL
