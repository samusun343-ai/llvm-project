//===-- WinCE implementation of uname -------------------------*- C++ -*-===//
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

#include "src/sys/utsname/uname.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/struct_utsname.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, uname, (struct utsname *buf)) {
wince::ext::UtsName out;
  int rc = wince::ext::uname_impl(&out);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  if (buf == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  __builtin_memset(buf, 0, sizeof(*buf));
  __builtin_memcpy(buf->sysname, out.sysname, sizeof(out.sysname));
  __builtin_memcpy(buf->nodename, out.nodename, sizeof(out.nodename));
  __builtin_memcpy(buf->release, out.release, sizeof(out.release));
  __builtin_memcpy(buf->version, out.version, sizeof(out.version));
  __builtin_memcpy(buf->machine, out.machine, sizeof(out.machine));
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
