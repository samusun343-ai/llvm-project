//===-- Definition of pthread_rwlock_t type -----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_TYPES_PTHREAD_RWLOCK_T_H
#define LLVM_LIBC_TYPES_PTHREAD_RWLOCK_T_H

#ifdef __WINCE__
// FIFO waiter queue shared with the condvar design; readers at the
// head are granted as a batch, a writer alone (writer preference by
// queue order).  libc-min ABI.
typedef struct {
  volatile unsigned int __state;
  union __attribute__((aligned(8))) {
    unsigned char __cs[64];
    void *__cs_align[8];
  };
  void *__head;
  void *__tail;
  unsigned int __readers;
  unsigned int __writers_waiting;
  int __writer_active;
  void *__writer_owner; // pthread_t
} pthread_rwlock_t;
#else
#include "__futex_word.h"
#include "pid_t.h"
typedef struct {
  struct {
    unsigned __is_pshared : 1;
    unsigned __preference : 1;
    int __state;
    __futex_word __wait_queue_mutex;
    __futex_word __pending_readers;
    __futex_word __pending_writers;
    __futex_word __reader_serialization;
    __futex_word __writer_serialization;
  } __raw;
  pid_t __writer_tid;
} pthread_rwlock_t;
#endif

#endif // LLVM_LIBC_TYPES_PTHREAD_RWLOCK_T_H
