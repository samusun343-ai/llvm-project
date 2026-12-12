//===-- Definition of thrd_t type ---------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_TYPES___THREAD_TYPE_H
#define LLVM_LIBC_TYPES___THREAD_TYPE_H

#ifdef __WINCE__
// WinCE has no GetCurrentThreadId/TlsAlloc: a thread is identified by
// its stack range and pthread_t is a pointer to the implementation
// descriptor (NULL is the null thread).  This is the libc-min ABI
// this port replaces; see design/libc-migration.md stage L4.
struct __wince_pthread;
typedef struct __wince_pthread *__thread_type;
#else
typedef struct {
  void *__attrib;
} __thread_type;
#endif

#endif // LLVM_LIBC_TYPES___THREAD_TYPE_H
