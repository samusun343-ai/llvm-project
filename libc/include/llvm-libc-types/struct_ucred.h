//===-- Definition of struct_ucred type ----------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_TYPES_STRUCT_UCRED_H
#define LLVM_LIBC_TYPES_STRUCT_UCRED_H

struct ucred {
  int pid;
  unsigned int uid;
  unsigned int gid;
};

#endif // LLVM_LIBC_TYPES_STRUCT_UCRED_H
