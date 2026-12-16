//===-- WinCE implementation of dladdr -------------------------*- C++ -*-===//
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

#include "src/dlfcn/dladdr.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/posix.h"
#include "hdr/types/Dl_info.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, dladdr, (const void *addr, Dl_info *info)) {
if (info == nullptr)
    return 0;
  wince::DlAddrResult result;
  if (wince::dl_addr(addr, &result) != 0)
    return 0;
  info->dli_fname = result.fname;
  info->dli_fbase = result.fbase;
  info->dli_sname = result.sname;
  info->dli_saddr = result.saddr;
  return 1;
}

} // namespace LIBC_NAMESPACE_DECL
