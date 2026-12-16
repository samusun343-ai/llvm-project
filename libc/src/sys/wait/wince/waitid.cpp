//===-- WinCE implementation of waitid -------------------------*- C++ -*-===//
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

#include "src/sys/wait/waitid.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/idtype_t.h"
#include "hdr/types/id_t.h"
#include "hdr/types/siginfo_t.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, waitid, (idtype_t idtype, id_t id, siginfo_t *infop, int options)) {
int32_t pid = 0;
  int code = 0, status = 0;
  int rc = wince::ext::waitid_impl(idtype, static_cast<int32_t>(id), options,
                                   &pid, &code, &status);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  if (infop != nullptr) {
    __builtin_memset(infop, 0, sizeof(*infop));
    infop->si_signo = 17; // SIGCHLD
    infop->si_code = code;
    infop->si_pid = pid;
    infop->si_status = status;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
