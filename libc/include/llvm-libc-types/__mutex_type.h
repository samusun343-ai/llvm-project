//===-- Definition of a common mutex type -------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_TYPES___MUTEX_TYPE_H
#define LLVM_LIBC_TYPES___MUTEX_TYPE_H

#ifdef __WINCE__
// WinCE mutex: an opaque CRITICAL_SECTION (64 bytes of storage, the
// layout is OS-private) plus owner/recursion tracking, with a lazy
// materialisation state word so PTHREAD_MUTEX_INITIALIZER (all zero
// apart from the type) works without INIT_ONCE.  Field order and
// sizes are the libc-min ABI; mtx_t shares this type.
typedef struct {
  volatile unsigned int __state; // 0=static, 1=materialising, 2=ready, 3=dead
  union __attribute__((aligned(8))) {
    unsigned char __cs[64];
    void *__cs_align[8];
  };
  int __type;
  void *__owner; // pthread_t of the owner, NULL when unlocked
  unsigned int __count;
} __mutex_type;
#else
#include "__futex_word.h"
#include "pid_t.h"
#include "size_t.h"

typedef struct {
#if defined(__linux__)
  __futex_word __ftxw;
#else
#error "Mutex type not defined for the target platform."
#endif

  unsigned int __priority_inherit : 1;
  unsigned int __recursive : 1;
  unsigned int __robust : 1;
  unsigned int __pshared : 1;
  unsigned int __error_checking : 1;

  pid_t __owner;
  size_t __lock_count;
} __mutex_type;
#endif

#endif // LLVM_LIBC_TYPES___MUTEX_TYPE_H
