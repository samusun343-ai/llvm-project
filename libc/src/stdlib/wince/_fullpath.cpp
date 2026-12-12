//===-- WinCE implementation of _fullpath ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdlib/_fullpath.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(char *, _fullpath,
                   (char *abs_path, const char *rel_path, size_t maxlen)) {
  // Resolve against the emulated cwd.  Backslashes are
  // normalised to '/'; ".." and "." components are collapsed
  // textually and the path need not exist (MSVC semantics).
  // Returns nullptr on overflow of maxlen.
  if (rel_path == nullptr || rel_path[0] == 0)
    rel_path = ".";
  char joined[1024];
  size_t jlen = 0;
  bool absolute = rel_path[0] == '/' || rel_path[0] == '\\' ||
                  (rel_path[0] && rel_path[1] == ':');
  if (!absolute) {
    const char *cwd = wince::cwd();
    size_t n = 0;
    while (cwd[n])
      ++n;
    if (n + 1 >= sizeof(joined))
      return nullptr;
    for (size_t i = 0; i < n; ++i)
      joined[i] = cwd[i];
    jlen = n;
    if (jlen == 0 || joined[jlen - 1] != '/')
      joined[jlen++] = '/';
  }
  size_t rlen = 0;
  while (rel_path[rlen])
    ++rlen;
  if (jlen + rlen + 1 > sizeof(joined))
    return nullptr;
  for (size_t i = 0; i <= rlen; ++i)
    joined[jlen + i] = rel_path[i];
  for (char *p = joined; *p; ++p)
    if (*p == '\\')
      *p = '/';

  char out[1024];
  size_t olen = 0;
  out[0] = 0;
  const char *p = joined;
  if (p[0] && p[1] == ':')
    p += 2; // drop drive; CE paths have none
  while (*p) {
    while (*p == '/')
      ++p;
    if (!*p)
      break;
    const char *start = p;
    while (*p && *p != '/')
      ++p;
    size_t n = static_cast<size_t>(p - start);
    if (n == 1 && start[0] == '.')
      continue;
    if (n == 2 && start[0] == '.' && start[1] == '.') {
      while (olen > 1 && out[olen - 1] != '/')
        --olen;
      if (olen > 1)
        --olen; // the slash itself
      out[olen] = 0;
      continue;
    }
    if (olen + 1 + n + 1 > sizeof(out))
      return nullptr;
    out[olen++] = '/';
    for (size_t i = 0; i < n; ++i)
      out[olen++] = start[i];
    out[olen] = 0;
  }
  if (olen == 0) {
    out[0] = '/';
    out[1] = 0;
    olen = 1;
  }
  if (abs_path == nullptr) {
    abs_path = static_cast<char *>(wince::heap_alloc(olen + 1));
    if (abs_path == nullptr)
      return nullptr;
  } else if (olen + 1 > maxlen) {
    return nullptr;
  }
  for (size_t i = 0; i <= olen; ++i)
    abs_path[i] = out[i];
  return abs_path;
}

} // namespace LIBC_NAMESPACE_DECL
