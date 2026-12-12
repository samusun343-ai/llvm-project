//===-- Definition of pthread_rwlockattr_t type -------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_TYPES_PTHREAD_RWLOCKATTR_T_H
#define LLVM_LIBC_TYPES_PTHREAD_RWLOCKATTR_T_H

#ifdef __WINCE__
typedef struct {
  int __pshared;
  int __pref;
} pthread_rwlockattr_t;
#else
typedef struct {
  int pshared;
  int pref;
} pthread_rwlockattr_t;
#endif

#endif // LLVM_LIBC_TYPES_PTHREAD_RWLOCKATTR_T_H
