//===-- WinCE implementation of uname ---------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX extension surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/ext.cpp), which carries the
// emulation semantics and their stated limits (device facts
// only: Windows CE, hostname, 6.0, armv5tej).
//
// The fields are copied one by one, never cast: the public
// struct utsname fields are 1024 bytes on this target
// (__UTS_NAME_LENGTH falls through to the arbitrary default
// for non-Linux/non-Apple), while ext::UtsName uses the
// 65-byte UTS layout.  Casting one onto the other left
// release/version/machine reading as empty padding.

#include "src/sys/utsname/uname.h"

#include "hdr/errno_macros.h"
#include "hdr/types/struct_utsname.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {
namespace {

void copy_field(char *dst, size_t cap, const char *src) {
  size_t i = 0;
  while (i + 1 < cap && src[i] != '\0') {
    dst[i] = src[i];
    ++i;
  }
  if (cap > 0)
    dst[i] = '\0';
}

} // namespace

LLVM_LIBC_FUNCTION(int, uname, (struct utsname *name)) {
  if (name == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  wince::ext::UtsName out;
  int rc = wince::ext::uname_impl(&out);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  copy_field(name->sysname, sizeof(name->sysname), out.sysname);
  copy_field(name->nodename, sizeof(name->nodename), out.nodename);
  copy_field(name->release, sizeof(name->release), out.release);
  copy_field(name->version, sizeof(name->version), out.version);
  copy_field(name->machine, sizeof(name->machine), out.machine);
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
