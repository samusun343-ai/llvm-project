//===-- WinCE implementation of getpwnam_r -------------------------*- C++ -*-===//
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

#include "src/unistd/getpwnam_r.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "hdr/types/struct_passwd.h"
#include "hdr/types/size_t.h"
#include "src/unistd/getpwuid_r.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, getpwnam_r, (const char *name, struct passwd *pwd, char *buf, size_t buflen, struct passwd **result)) {
if (name == nullptr || pwd == nullptr || buf == nullptr ||
      result == nullptr)
    return EINVAL;
  *result = nullptr;
  const char *want = "wince";
  bool match = true;
  for (int i = 0;; ++i) {
    if (name[i] != want[i]) { match = false; break; }
    if (name[i] == '\0') break;
  }
  if (!match)
    return 0; // not found
  return getpwuid_r(0, pwd, buf, buflen, result);
}

} // namespace LIBC_NAMESPACE_DECL
