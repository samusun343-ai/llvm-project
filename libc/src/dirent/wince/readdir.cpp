//===-- WinCE implementation of readdir -------------------------*- C++ -*-===//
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

#include "src/dirent/readdir.h"

#include "src/__support/OSUtil/wince/posix.h"
#include "hdr/types/DIR.h"
#include "hdr/types/struct_dirent.h"
#include "hdr/errno_macros.h"
#include <stddef.h>
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(struct ::dirent *, readdir, (::DIR *dir)) {
  if (dir == nullptr) {
    libc_errno = EBADF;
    return nullptr;
  }
  auto *stream = reinterpret_cast<wince::DirStream *>(dir);
  const wince::DirEntry *entry = wince::dir_read(stream);
  if (entry == nullptr)
    return nullptr; // EOF, errno untouched
  // struct dirent has d_name[1] upstream; the snapshot entry
  // carries a full 256-byte name after the same prefix layout
  // (ino, type), so return a stream-owned copy in that shape.
  static thread_local struct {
    ino_t d_ino;
    unsigned char d_type;
    char d_name[256];
  } current;
  current.d_ino = static_cast<ino_t>(entry->ino);
  current.d_type = entry->type;
  for (size_t i = 0; i < sizeof(current.d_name); ++i)
    current.d_name[i] = entry->name[i];
  return reinterpret_cast<struct ::dirent *>(&current);
}

} // namespace LIBC_NAMESPACE_DECL
