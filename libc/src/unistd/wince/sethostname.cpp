//===-- WinCE implementation of sethostname --------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX extension surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/ext.cpp), which carries the
// emulation semantics and their stated limits.  The counterpart
// of gethostname: the name lands in the UTS-namespace hostname
// state (posix2_mount_ns.cpp when that layer is linked, an
// ext.cpp fallback otherwise), so gethostname/uname in this
// process report it and unshare(CLONE_NEWUTS) separation holds.
// Emulated: the device hostname itself is not changed (no
// coredll/ws2 setter is used), so other processes still see the
// device name unless they inherit the namespace state.

#include "src/unistd/sethostname.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, sethostname, (const char *name, size_t len)) {
  int rc = wince::ext::sethostname_impl(name, len);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
