//===-- Definition of struct __pthread_cleanup_buffer type -------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The buffer the pthread_cleanup_push/pop macros (WinCE, in
// pthread-macros.h) allocate on the caller's stack.  Its layout is
// the ABI between those macros and __pthread_cleanup_push/pop.

#ifndef LLVM_LIBC_TYPES_STRUCT___PTHREAD_CLEANUP_BUFFER_H
#define LLVM_LIBC_TYPES_STRUCT___PTHREAD_CLEANUP_BUFFER_H

struct __pthread_cleanup_buffer {
  void (*__routine)(void *);
  void *__arg;
  struct __pthread_cleanup_buffer *__prev;
};

#endif // LLVM_LIBC_TYPES_STRUCT___PTHREAD_CLEANUP_BUFFER_H
