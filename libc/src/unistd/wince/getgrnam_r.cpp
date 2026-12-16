//===-- WinCE implementation of getgrnam_r -------------------------*- C++ -*-===//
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

#include "src/unistd/getgrnam_r.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "hdr/types/struct_group.h"
#include "hdr/types/size_t.h"
#include "src/unistd/getgrgid_r.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, getgrnam_r, (const char *name, struct group *grp, char *buf, size_t buflen, struct group **result)) {
if (name == nullptr)
    return EINVAL;
  const char *want = "wince";
  bool match = true;
  for (int i = 0;; ++i) {
    if (name[i] != want[i]) { match = false; break; }
    if (name[i] == '\0') break;
  }
  if (!match) {
    if (result != nullptr)
      *result = nullptr;
    return 0;
  }
  return getgrgid_r(0, grp, buf, buflen, result);
}

} // namespace LIBC_NAMESPACE_DECL
