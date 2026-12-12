//===-- Definition of pthread_condattr_t type ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_TYPES_PTHREAD_CONDATTR_T_H
#define LLVM_LIBC_TYPES_PTHREAD_CONDATTR_T_H

#include "clockid_t.h"

#ifdef __WINCE__
// libc-min field order (pshared first).
typedef struct {
  int __pshared;
  clockid_t __clock;
} pthread_condattr_t;
#else
typedef struct {
  clockid_t clock;
  int pshared;
} pthread_condattr_t;
#endif

#endif // LLVM_LIBC_TYPES_PTHREAD_CONDATTR_T_H
