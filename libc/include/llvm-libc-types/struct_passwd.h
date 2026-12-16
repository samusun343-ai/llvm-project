//===-- Definition of struct passwd --------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// WinCE has no passwd database and no upstream pwd.yaml yet; the
// public pwd.h is a sysroot extension header
// (wince-sysroot/ext-include/pwd.h) with this exact layout.  This
// type header is the single definition the libc build itself uses
// (getpwuid_r), so the two cannot drift in field order.

#ifndef LLVM_LIBC_TYPES_STRUCT_PASSWD_H
#define LLVM_LIBC_TYPES_STRUCT_PASSWD_H

#include "gid_t.h"
#include "uid_t.h"

struct passwd {
  char *pw_name;
  char *pw_passwd;
  uid_t pw_uid;
  gid_t pw_gid;
  char *pw_gecos;
  char *pw_dir;
  char *pw_shell;
};

#endif // LLVM_LIBC_TYPES_STRUCT_PASSWD_H
