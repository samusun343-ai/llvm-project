//===-- Definition of __barrier_type type -------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_TYPES__BARRIER_TYPE_H
#define LLVM_LIBC_TYPES__BARRIER_TYPE_H

#ifdef __WINCE__
// Barrier over the WinCE mutex/condvar pair, phase-counted so a fast
// thread re-entering for the next phase cannot be confused with a
// slow thread still leaving the previous one.
#include "pthread_cond_t.h"
#include "pthread_mutex_t.h"

typedef struct {
  unsigned int __expected;
  unsigned int __waiting;
  unsigned int __phase;
  int __pshared;
  pthread_mutex_t __mutex;
  pthread_cond_t __cond;
} __barrier_type;
#else
#include <stdbool.h>

typedef struct __attribute__((aligned(8 /* alignof (Barrier) */))) {
  unsigned expected;
  unsigned waiting;
  bool blocking;
  char entering[24 /* sizeof (CndVar) */];
  char exiting[24 /* sizeof (CndVar) */];
  char mutex[24 /* sizeof (Mutex) */];
} __barrier_type;
#endif

#endif // LLVM_LIBC_TYPES__BARRIER_TYPE_H
