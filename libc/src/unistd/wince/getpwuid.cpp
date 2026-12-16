//===-- WinCE implementation of getpwuid -------------------------*- C++ -*-===//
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

#include "src/unistd/getpwuid.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "hdr/types/struct_passwd.h"
#include "hdr/types/uid_t.h"
#include "src/unistd/getpwuid_r.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(struct passwd *, getpwuid, (uid_t uid)) {
static thread_local struct passwd pwd;
  static thread_local char buf[256];
  struct passwd *result = nullptr;
  if (getpwuid_r(uid, &pwd, buf, sizeof(buf), &result) != 0)
    return nullptr;
  return result;
}

} // namespace LIBC_NAMESPACE_DECL
