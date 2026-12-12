//===-- Definition of pthread_attr_t type -------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_TYPES_PTHREAD_ATTR_T_H
#define LLVM_LIBC_TYPES_PTHREAD_ATTR_T_H

#include "size_t.h"

#ifdef __WINCE__
// libc-min field order; __stack is appended for
// pthread_attr_setstack/getstack (stored, not used: CreateThread
// always allocates the stack on WinCE).
#include "struct_sched_param.h"

typedef struct {
  int __detachstate;
  int __inheritsched;
  int __schedpolicy;
  struct sched_param __schedparam;
  size_t __stacksize;
  size_t __guardsize;
  void *__stack;
} pthread_attr_t;
#else
typedef struct {
  int __detachstate;
  void *__stack;
  size_t __stacksize;
  size_t __guardsize;
} pthread_attr_t;
#endif

#endif // LLVM_LIBC_TYPES_PTHREAD_ATTR_T_H
