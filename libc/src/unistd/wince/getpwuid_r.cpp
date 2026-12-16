//===-- WinCE implementation of getpwuid_r -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Single-user device, no passwd database: uid 0 (the only uid,
// getuid() == 0) synthesises one entry so home_dir lookups get a
// defined answer; any other uid is not found (result = nullptr,
// return 0, per POSIX).  pw_dir is "/" -- there is no per-user
// home; HOME in the environment overrides it in std.

#include "src/unistd/getpwuid_r.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"
#include "src/string/memory_utils/inline_memcpy.h"

namespace LIBC_NAMESPACE_DECL {
namespace {

size_t str_len(const char *s) {
  size_t n = 0;
  while (s[n] != '\0')
    ++n;
  return n;
}

// Copy `s` into buf at *pos; returns the copy or nullptr (ERANGE).
char *place(char *buf, size_t buflen, size_t *pos, const char *s) {
  size_t n = str_len(s) + 1;
  if (*pos + n > buflen)
    return nullptr;
  char *dst = buf + *pos;
  inline_memcpy(dst, s, n);
  *pos += n;
  return dst;
}

} // namespace

LLVM_LIBC_FUNCTION(int, getpwuid_r,
                   (uid_t uid, struct passwd *pwd, char *buf, size_t buflen,
                    struct passwd **result)) {
  if (result == nullptr)
    return EINVAL;
  *result = nullptr;
  if (pwd == nullptr || buf == nullptr)
    return EINVAL;
  if (uid != 0)
    return 0; // not found: *result stays nullptr
  size_t pos = 0;
  pwd->pw_name = place(buf, buflen, &pos, "wince");
  pwd->pw_passwd = place(buf, buflen, &pos, "");
  pwd->pw_gecos = place(buf, buflen, &pos, "WinCE user");
  pwd->pw_dir = place(buf, buflen, &pos, "/");
  pwd->pw_shell = place(buf, buflen, &pos, "");
  if (pwd->pw_name == nullptr || pwd->pw_passwd == nullptr ||
      pwd->pw_gecos == nullptr || pwd->pw_dir == nullptr ||
      pwd->pw_shell == nullptr)
    return ERANGE;
  pwd->pw_uid = 0;
  pwd->pw_gid = 0;
  *result = pwd;
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
