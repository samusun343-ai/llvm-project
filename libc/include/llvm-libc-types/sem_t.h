//===-- Definition of sem_t type ----------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_TYPES_SEM_T_H
#define LLVM_LIBC_TYPES_SEM_T_H

// 32 bytes of storage: handle, magic, count estimate, named flag
// (see src/__support/OSUtil/wince/ext.cpp).  The layout is the
// contract with the Rust libc crate ([usize; 8] on this target).
typedef union {
  char __size[32];
  long __align;
} sem_t;

#endif // LLVM_LIBC_TYPES_SEM_T_H
