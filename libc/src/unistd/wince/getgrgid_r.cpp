//===-- WinCE implementation of getgrgid_r -------------------------*- C++ -*-===//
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

#include "src/unistd/getgrgid_r.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "hdr/types/struct_group.h"
#include "hdr/types/gid_t.h"
#include "hdr/types/size_t.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, getgrgid_r, (gid_t gid, struct group *grp, char *buf, size_t buflen, struct group **result)) {
if (grp == nullptr || buf == nullptr || result == nullptr)
    return EINVAL;
  *result = nullptr;
  if (gid != 0)
    return 0; // not found: only group 0 exists
  if (buflen < 16)
    return ERANGE;
  char *p = buf;
  const char *name = "wince";
  grp->gr_name = p;
  while (*name != '\0')
    *p++ = *name++;
  *p++ = '\0';
  grp->gr_passwd = p;
  *p++ = 'x';
  *p++ = '\0';
  grp->gr_gid = 0;
  grp->gr_mem = reinterpret_cast<char **>(p);
  grp->gr_mem[0] = nullptr;
  *result = grp;
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
