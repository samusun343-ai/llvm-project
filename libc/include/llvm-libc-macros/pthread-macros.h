//===-- Definition of pthread macros --------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_MACROS_PTHREAD_MACRO_H
#define LLVM_LIBC_MACROS_PTHREAD_MACRO_H

#ifdef __WINCE__
// WinCE values are the libc-min ABI this port replaces (stage L4):
// pthread_t is a descriptor pointer (NULL is the null thread),
// pthread_once_t is a plain unsigned int, and the mutex type numbers
// are NORMAL/RECURSIVE/ERRORCHECK = 0/1/2.  Deviations, stated
// plainly: PTHREAD_MUTEX_NORMAL behaves as recursive (the underlying
// CRITICAL_SECTION is recursive; relocking a normal mutex is
// undefined in POSIX and deadlocking on purpose was judged worse),
// there is no cancellation or process-shared objects
// (PTHREAD_PROCESS_SHARED is rejected with ENOTSUP), scheduling
// policy/priority attributes are stored, not applied, and
// pthread_exit() from the main thread parks it.
#define PTHREAD_NULL 0

#define PTHREAD_CREATE_JOINABLE 0
#define PTHREAD_CREATE_DETACHED 1
#define PTHREAD_INHERIT_SCHED 0
#define PTHREAD_EXPLICIT_SCHED 1
#define PTHREAD_SCOPE_SYSTEM 0
#define PTHREAD_SCOPE_PROCESS 1

#define PTHREAD_MUTEX_NORMAL 0
#define PTHREAD_MUTEX_RECURSIVE 1
#define PTHREAD_MUTEX_ERRORCHECK 2
#define PTHREAD_MUTEX_DEFAULT PTHREAD_MUTEX_NORMAL

#define PTHREAD_MUTEX_STALLED 0
#define PTHREAD_MUTEX_ROBUST 1

#define PTHREAD_BARRIER_SERIAL_THREAD -1

#define PTHREAD_ONCE_INIT 0u
#define PTHREAD_KEYS_MAX 128
#ifndef PTHREAD_DESTRUCTOR_ITERATIONS
#define PTHREAD_DESTRUCTOR_ITERATIONS 4
#endif

#define PTHREAD_PROCESS_PRIVATE 0
#define PTHREAD_PROCESS_SHARED 1

#define PTHREAD_MUTEX_INITIALIZER                                              \
  { 0, {{0}}, PTHREAD_MUTEX_NORMAL, 0, 0 }
#define PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP                                 \
  { 0, {{0}}, PTHREAD_MUTEX_RECURSIVE, 0, 0 }
#define PTHREAD_ERRORCHECK_MUTEX_INITIALIZER_NP                                \
  { 0, {{0}}, PTHREAD_MUTEX_ERRORCHECK, 0, 0 }
#define PTHREAD_COND_INITIALIZER                                               \
  { 0, {{0}}, 0, 0, 0 /* CLOCK_REALTIME */ }
#define PTHREAD_RWLOCK_INITIALIZER                                             \
  { 0, {{0}}, 0, 0, 0, 0, 0, 0 }

// Cleanup handlers (macro form, as POSIX permits); the buffer type
// is llvm-libc-types/struct___pthread_cleanup_buffer.h.
#define pthread_cleanup_push(routine, arg)                                     \
  do {                                                                         \
    struct __pthread_cleanup_buffer __cleanup_buffer;                          \
    __pthread_cleanup_push(&__cleanup_buffer, (routine), (arg))
#define pthread_cleanup_pop(execute)                                           \
  __pthread_cleanup_pop(&__cleanup_buffer, (execute));                         \
  }                                                                            \
  while (0)
#else
#define PTHREAD_NULL {0}

#define PTHREAD_CREATE_JOINABLE 0
#define PTHREAD_CREATE_DETACHED 1
#define PTHREAD_INHERIT_SCHED 0
#define PTHREAD_EXPLICIT_SCHED 1
#define PTHREAD_SCOPE_SYSTEM 0
#define PTHREAD_SCOPE_PROCESS 1

#define PTHREAD_MUTEX_NORMAL 0
#define PTHREAD_MUTEX_ERRORCHECK 1
#define PTHREAD_MUTEX_RECURSIVE 2
#define PTHREAD_MUTEX_DEFAULT PTHREAD_MUTEX_NORMAL

#define PTHREAD_MUTEX_STALLED 0
#define PTHREAD_MUTEX_ROBUST 1

#define PTHREAD_BARRIER_SERIAL_THREAD -1

#define PTHREAD_ONCE_INIT {0}
#define PTHREAD_KEYS_MAX 1024
#define PTHREAD_DESTRUCTOR_ITERATIONS 4

#define PTHREAD_PROCESS_PRIVATE 0
#define PTHREAD_PROCESS_SHARED 1
#endif

#ifndef __WINCE__
#ifdef __linux__
#define PTHREAD_MUTEX_INITIALIZER                                              \
  {                                                                            \
      /* .__ftxw = */ {0},    /* .__priority_inherit = */ 0,                   \
      /* .__recursive = */ 0, /* .__robust = */ 0,                             \
      /* .__pshared = */ 0,   /* .__error_checking = */ 0,                     \
      /* .__owner = */ 0,     /* .__lock_count = */ 0,                         \
  }
#else
#define PTHREAD_MUTEX_INITIALIZER                                              \
  {                                                                            \
      /* .__ftxw = */ {0},    /* .__priority_inherit = */ 0,                   \
      /* .__recursive = */ 0, /* .__robust = */ 0,                             \
      /* .__pshared = */ 0,   /* .__error_checking = */ 0,                     \
      /* .__owner = */ 0,     /* .__lock_count = */ 0,                         \
  }
#endif

#define PTHREAD_COND_INITIALIZER                                               \
  {                                                                            \
      /* .__waiter_queue = */ {{NULL, NULL}},                                  \
      /* .__futex = */ {0},                                                    \
      /* .__is_shared = */ 0,                                                  \
      /* .__is_realtime = */ 1,                                                \
      /* .__padding = */ {0},                                                  \
  }

#define PTHREAD_RWLOCK_INITIALIZER                                             \
  {                                                                            \
      /* .__raw = */ {                                                         \
          /* .__is_pshared = */ 0,                                             \
          /* .__preference = */ 0,                                             \
          /* .__state = */ 0,                                                  \
          /* .__wait_queue_mutex = */ {0},                                     \
          /* .__pending_readers = */ {0},                                      \
          /* .__pending_writers = */ {0},                                      \
          /* .__reader_serialization = */ {0},                                 \
          /* .__writer_serialization = */ {0},                                 \
      },                                                                       \
      /* .__write_tid = */ 0,                                                  \
  }

#endif // !__WINCE__

#define PTHREAD_CANCEL_ENABLE 0
#define PTHREAD_CANCEL_DISABLE 1
#define PTHREAD_CANCEL_DEFERRED 0
#define PTHREAD_CANCEL_ASYNCHRONOUS 1
#define PTHREAD_CANCELED ((void *)-1)

// glibc extensions
#define PTHREAD_STACK_MIN (1 << 14) // 16KB
#define PTHREAD_RWLOCK_PREFER_READER_NP 0
#define PTHREAD_RWLOCK_PREFER_WRITER_NP 1
#define PTHREAD_RWLOCK_PREFER_WRITER_NONRECURSIVE_NP 2

#endif // LLVM_LIBC_MACROS_PTHREAD_MACRO_H
