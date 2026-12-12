//===-- WinCE implementation of _splitpath --------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdlib/_splitpath.h"

#include "src/__support/common.h"

#include <stddef.h>
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(void, _splitpath,
                   (const char *path, char *drive, char *dir,
                    char *fname, char *ext)) {
  // Pure string surgery.  WinCE has no drive letters; a leading
  // "X:" is still recognised and reported as the drive so
  // desktop-style paths round-trip.  Separators are '/' and
  // '\\'.  Any output pointer may be nullptr.
  const char *p = path;
  if (drive)
    drive[0] = 0;
  if (p[0] && p[1] == ':') {
    if (drive) {
      drive[0] = p[0];
      drive[1] = ':';
      drive[2] = 0;
    }
    p += 2;
  }
  const char *slash = nullptr;
  const char *dot = nullptr;
  for (const char *q = p; *q; ++q) {
    if (*q == '/' || *q == '\\') {
      slash = q;
      dot = nullptr;
    } else if (*q == '.') {
      dot = q;
    }
  }
  const char *base = slash ? slash + 1 : p;
  auto copy_n = [](char *dst, const char *src, size_t n) {
    for (size_t i = 0; i < n; ++i)
      dst[i] = src[i];
    dst[n] = 0;
  };
  if (dir)
    copy_n(dir, p, slash ? static_cast<size_t>(slash + 1 - p) : 0);
  if (fname) {
    size_t n = 0;
    if (dot)
      n = static_cast<size_t>(dot - base);
    else
      while (base[n])
        ++n;
    copy_n(fname, base, n);
  }
  if (ext) {
    if (dot) {
      size_t i = 0;
      while (dot[i]) {
        ext[i] = dot[i];
        ++i;
      }
      ext[i] = 0;
    } else {
      ext[0] = 0;
    }
  }
}

} // namespace LIBC_NAMESPACE_DECL
