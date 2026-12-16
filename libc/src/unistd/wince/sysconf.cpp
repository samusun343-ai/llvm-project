//===-- WinCE implementation of sysconf -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L3 (design/libc-migration.md): thin entrypoint over the
// WinCE OS layer (src/__support/OSUtil/wince/), which carries the
// libc-min file.c/posix.c semantics.

#include "src/unistd/sysconf.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(long, sysconf, (int name)) {
  switch (name) {
  case 0: // _SC_PAGESIZE
    return 4096;
  case 1: // _SC_OPEN_MAX == fd table size
    return wince::MAX_FDS;
  case 2: // _SC_CLK_TCK
    return 1000;
  case 3: // _SC_IOV_MAX
    return 1024;
  // Contract additions for Rust std (rust/std-full-report.md 5.2):
  // numbering continues the libc-min sequence and matches the
  // libc crate's BASE-ADD constants.
  case 4: // _SC_NPROCESSORS_ONLN (single-core ARM926EJ-S)
  case 5: // _SC_NPROCESSORS_CONF
    return 1;
  case 6: // _SC_HOST_NAME_MAX
    return 255;
  case 7: // _SC_GETPW_R_SIZE_MAX
    return 1024;
  case 8: // _SC_THREAD_STACK_MIN
    return 16384;
  case 9:  // _SC_PHYS_PAGES
  case 10: // _SC_AVPHYS_PAGES
    // Indeterminate: no memory-status entry point is imported,
    // so report -1 without setting errno, as POSIX allows.
    return -1;
  default:
    libc_errno = EINVAL;
    return -1;
  }
}

} // namespace LIBC_NAMESPACE_DECL
