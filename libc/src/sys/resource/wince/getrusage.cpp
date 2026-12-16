//===-- WinCE implementation of getrusage -------------------------*- C++ -*-===//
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

#include "src/sys/resource/getrusage.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/struct_rusage.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, getrusage, (int who, struct rusage *usage)) {
wince::ext::RUsage out;
  int rc = wince::ext::getrusage_impl(who, &out);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  if (usage == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  __builtin_memset(usage, 0, sizeof(*usage));
  usage->ru_utime.tv_sec = out.utime_sec;
  usage->ru_utime.tv_usec = out.utime_usec;
  usage->ru_stime.tv_sec = out.stime_sec;
  usage->ru_stime.tv_usec = out.stime_usec;
  usage->ru_maxrss = out.maxrss;
  usage->ru_minflt = out.minflt;
  usage->ru_majflt = out.majflt;
  usage->ru_nvcsw = out.nvcsw;
  usage->ru_nivcsw = out.nivcsw;
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
