//===-- WinCE implementation of sigwaitinfo -------------------------*- C++ -*-===//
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

#include "src/signal/sigwaitinfo.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/sigset_t.h"
#include "hdr/types/siginfo_t.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, sigwaitinfo, (const sigset_t *set, siginfo_t *info)) {
wince::ext::SigSet in{};
  if (set != nullptr)
    __builtin_memcpy(&in, set, sizeof(in));
  wince::ext::SigInfo info_out{};
  int rc = wince::ext::sigwaitinfo_impl(&in, &info_out, 0, 0, false);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  if (info != nullptr) {
    __builtin_memset(info, 0, sizeof(*info));
    info->si_signo = info_out.signo;
    info->si_code = info_out.code;
    info->si_pid = info_out.pid;
    info->si_uid = info_out.uid;
    info->si_value.sival_int = info_out.value;
    info->si_status = info_out.status;
  }
  return info_out.signo;
}

} // namespace LIBC_NAMESPACE_DECL
