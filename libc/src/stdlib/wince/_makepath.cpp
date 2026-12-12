//===-- WinCE implementation of _makepath ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdlib/_makepath.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(void, _makepath,
                   (char *path, const char *drive, const char *dir,
                    const char *fname, const char *ext)) {
  char *out = path;
  auto append = [&out](const char *s) {
    while (*s)
      *out++ = *s++;
  };
  if (drive && drive[0]) {
    *out++ = drive[0];
    *out++ = ':';
  }
  if (dir && dir[0]) {
    append(dir);
    if (out[-1] != '/' && out[-1] != '\\')
      *out++ = '\\';
  }
  if (fname && fname[0])
    append(fname);
  if (ext && ext[0]) {
    if (ext[0] != '.')
      *out++ = '.';
    append(ext);
  }
  *out = 0;
}

} // namespace LIBC_NAMESPACE_DECL
