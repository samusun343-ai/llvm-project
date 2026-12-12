/*===-- pthread.h - WinCE minimal libc (Phase 2b) -----------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * POSIX threads on the device primitives that actually exist
 * (ordinals verified against the device-generated coredll.def,
 * read-only reference; see design/pthread.md):
 *   CreateThread @492, ExitThread @6, WaitForSingleObject @497,
 *   CreateEventW @495, EventModify @494 (set=3; no SetEvent),
 *   CreateSemaphoreW @1238, ReleaseSemaphore @1239,
 *   CRITICAL_SECTION @2-5 + TryEnterCriticalSection @1233,
 *   Sleep @496, VirtualQuery @527.
 * Absent and therefore not used: TlsAlloc/TlsFree, GetCurrentThreadId,
 * SRWLOCK, CONDITION_VARIABLE, INIT_ONCE.
 *
 * Thread identity: with no GetCurrentThreadId and no TLS slot
 * allocation, a thread is identified by its stack range, the same
 * mechanism compiler-rt's emutls WinCE branch uses.  pthread_create's
 * trampoline determines the new thread's stack extent (VirtualQuery
 * allocation walk, with a stack-size-based estimate as fallback),
 * registers it with emutls so thread_local/errno/__cxa_eh_globals are
 * per-thread, and unregisters after key destructors (which include
 * the C++ thread_local destructors via __cxa_thread_atexit) have run.
 * Threads created directly with CreateThread are not registered:
 * they share the default emutls context and a shared "foreign"
 * pthread descriptor.  Use pthread_create.
 *
 * Deviations, stated plainly:
 *   - PTHREAD_MUTEX_NORMAL behaves as recursive (the underlying
 *     CRITICAL_SECTION is recursive).  Relocking a normal mutex is
 *     undefined in POSIX; deadlocking on purpose was judged worse.
 *     PTHREAD_MUTEX_ERRORCHECK does return EDEADLK on relock.
 *   - No cancellation, no signals, no process-shared objects
 *     (PTHREAD_PROCESS_SHARED is rejected with ENOTSUP).
 *   - pthread_exit() from the main thread parks it; the process does
 *     not exit automatically when the last other thread finishes.
 *   - Scheduling policy/priority attributes are stored, not applied.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_PTHREAD_H
#define _WINCE_LIBCMIN_PTHREAD_H

#include <sched.h>
#include <stddef.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A thread descriptor owned by the implementation.  NULL is the
 * null thread (libc++'s _LIBCPP_NULL_THREAD shape). */
typedef struct __wince_pthread *pthread_t;

typedef unsigned int pthread_key_t;
typedef unsigned int pthread_once_t;

#define PTHREAD_ONCE_INIT 0u
#define PTHREAD_KEYS_MAX 128
#define PTHREAD_DESTRUCTOR_ITERATIONS 4
#define PTHREAD_STACK_MIN 16384u

#define PTHREAD_CREATE_JOINABLE 0
#define PTHREAD_CREATE_DETACHED 1
#define PTHREAD_INHERIT_SCHED 0
#define PTHREAD_EXPLICIT_SCHED 1
#define PTHREAD_SCOPE_SYSTEM 0
#define PTHREAD_SCOPE_PROCESS 1
#define PTHREAD_PROCESS_PRIVATE 0
#define PTHREAD_PROCESS_SHARED 1

#define PTHREAD_MUTEX_NORMAL 0
#define PTHREAD_MUTEX_RECURSIVE 1
#define PTHREAD_MUTEX_ERRORCHECK 2
#define PTHREAD_MUTEX_DEFAULT PTHREAD_MUTEX_NORMAL

/* Opaque CRITICAL_SECTION storage.  The real layout is OS-private;
 * 64 bytes is the same generous sizing crt/wince_api.h uses and must
 * be confirmed by on-device measurement before shrinking. */
typedef struct __wince_pthread_cs {
  unsigned char __opaque[64] __attribute__((aligned(8)));
} __wince_pthread_cs;

typedef struct {
  int __detachstate;
  int __inheritsched;
  int __schedpolicy;
  struct sched_param __schedparam;
  size_t __stacksize;
  size_t __guardsize;
} pthread_attr_t;

typedef struct {
  int __type;
  int __pshared;
} pthread_mutexattr_t;

typedef struct {
  int __pshared;
  clockid_t __clock;
} pthread_condattr_t;

typedef struct {
  int __pshared;
} pthread_rwlockattr_t;

/* The __state word is the lazy-initialisation state machine that
 * makes the static initializers work: 0 = zero-initialised (static
 * initializer, not yet materialised), 1 = materialising,
 * 2 = ready, 3 = destroyed.  All other fields are private. */
typedef struct {
  volatile unsigned int __state;
  __wince_pthread_cs __cs;
  int __type;
  pthread_t __owner;
  unsigned int __count;
} pthread_mutex_t;

#define PTHREAD_MUTEX_INITIALIZER                                              \
  { 0, {{0}}, PTHREAD_MUTEX_NORMAL, 0, 0 }
#define PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP                                 \
  { 0, {{0}}, PTHREAD_MUTEX_RECURSIVE, 0, 0 }
#define PTHREAD_ERRORCHECK_MUTEX_INITIALIZER_NP                                \
  { 0, {{0}}, PTHREAD_MUTEX_ERRORCHECK, 0, 0 }

/* Waiter queue nodes live on the waiting thread's stack; the queue
 * head/tail here are only touched under __cs. */
struct __wince_pthread_waiter;

typedef struct {
  volatile unsigned int __state;
  __wince_pthread_cs __cs;
  struct __wince_pthread_waiter *__head;
  struct __wince_pthread_waiter *__tail;
  clockid_t __clock;
} pthread_cond_t;

#define PTHREAD_COND_INITIALIZER                                               \
  { 0, {{0}}, 0, 0, CLOCK_REALTIME }

typedef struct {
  volatile unsigned int __state;
  __wince_pthread_cs __cs;
  struct __wince_pthread_waiter *__head;
  struct __wince_pthread_waiter *__tail;
  unsigned int __readers;
  unsigned int __writers_waiting;
  int __writer_active;
  pthread_t __writer_owner;
} pthread_rwlock_t;

#define PTHREAD_RWLOCK_INITIALIZER                                             \
  { 0, {{0}}, 0, 0, 0, 0, 0, 0 }

/* --- threads --- */
int pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                   void *(*start_routine)(void *), void *arg);
int pthread_join(pthread_t thread, void **retval);
int pthread_detach(pthread_t thread);
__attribute__((noreturn)) void pthread_exit(void *retval);
pthread_t pthread_self(void);
int pthread_equal(pthread_t t1, pthread_t t2);
int pthread_getcpuclockid(pthread_t thread, clockid_t *clock_id);

/* --- thread attributes --- */
int pthread_attr_init(pthread_attr_t *attr);
int pthread_attr_destroy(pthread_attr_t *attr);
int pthread_attr_setdetachstate(pthread_attr_t *attr, int detachstate);
int pthread_attr_getdetachstate(const pthread_attr_t *attr, int *detachstate);
int pthread_attr_setstacksize(pthread_attr_t *attr, size_t stacksize);
int pthread_attr_getstacksize(const pthread_attr_t *attr, size_t *stacksize);
int pthread_attr_setguardsize(pthread_attr_t *attr, size_t guardsize);
int pthread_attr_getguardsize(const pthread_attr_t *attr, size_t *guardsize);
int pthread_attr_setinheritsched(pthread_attr_t *attr, int inheritsched);
int pthread_attr_getinheritsched(const pthread_attr_t *attr, int *inheritsched);
int pthread_attr_setschedpolicy(pthread_attr_t *attr, int policy);
int pthread_attr_getschedpolicy(const pthread_attr_t *attr, int *policy);
int pthread_attr_setschedparam(pthread_attr_t *attr,
                               const struct sched_param *param);
int pthread_attr_getschedparam(const pthread_attr_t *attr,
                               struct sched_param *param);
int pthread_attr_setscope(pthread_attr_t *attr, int scope);
int pthread_attr_getscope(const pthread_attr_t *attr, int *scope);

/* --- mutexes --- */
int pthread_mutex_init(pthread_mutex_t *mutex,
                       const pthread_mutexattr_t *attr);
int pthread_mutex_destroy(pthread_mutex_t *mutex);
int pthread_mutex_lock(pthread_mutex_t *mutex);
int pthread_mutex_trylock(pthread_mutex_t *mutex);
int pthread_mutex_timedlock(pthread_mutex_t *mutex,
                            const struct timespec *abstime);
int pthread_mutex_clocklock(pthread_mutex_t *mutex, clockid_t clock_id,
                            const struct timespec *abstime);
int pthread_mutex_unlock(pthread_mutex_t *mutex);

int pthread_mutexattr_init(pthread_mutexattr_t *attr);
int pthread_mutexattr_destroy(pthread_mutexattr_t *attr);
int pthread_mutexattr_settype(pthread_mutexattr_t *attr, int type);
int pthread_mutexattr_gettype(const pthread_mutexattr_t *attr, int *type);
int pthread_mutexattr_setpshared(pthread_mutexattr_t *attr, int pshared);
int pthread_mutexattr_getpshared(const pthread_mutexattr_t *attr,
                                 int *pshared);

/* --- condition variables --- */
int pthread_cond_init(pthread_cond_t *cond, const pthread_condattr_t *attr);
int pthread_cond_destroy(pthread_cond_t *cond);
int pthread_cond_wait(pthread_cond_t *cond, pthread_mutex_t *mutex);
int pthread_cond_timedwait(pthread_cond_t *cond, pthread_mutex_t *mutex,
                           const struct timespec *abstime);
int pthread_cond_clockwait(pthread_cond_t *cond, pthread_mutex_t *mutex,
                           clockid_t clock_id,
                           const struct timespec *abstime);
int pthread_cond_signal(pthread_cond_t *cond);
int pthread_cond_broadcast(pthread_cond_t *cond);

int pthread_condattr_init(pthread_condattr_t *attr);
int pthread_condattr_destroy(pthread_condattr_t *attr);
int pthread_condattr_setpshared(pthread_condattr_t *attr, int pshared);
int pthread_condattr_getpshared(const pthread_condattr_t *attr, int *pshared);
int pthread_condattr_setclock(pthread_condattr_t *attr, clockid_t clock_id);
int pthread_condattr_getclock(const pthread_condattr_t *attr,
                              clockid_t *clock_id);

/* --- read/write locks --- */
int pthread_rwlock_init(pthread_rwlock_t *rwlock,
                        const pthread_rwlockattr_t *attr);
int pthread_rwlock_destroy(pthread_rwlock_t *rwlock);
int pthread_rwlock_rdlock(pthread_rwlock_t *rwlock);
int pthread_rwlock_tryrdlock(pthread_rwlock_t *rwlock);
int pthread_rwlock_timedrdlock(pthread_rwlock_t *rwlock,
                               const struct timespec *abstime);
int pthread_rwlock_clockrdlock(pthread_rwlock_t *rwlock, clockid_t clock_id,
                               const struct timespec *abstime);
int pthread_rwlock_wrlock(pthread_rwlock_t *rwlock);
int pthread_rwlock_trywrlock(pthread_rwlock_t *rwlock);
int pthread_rwlock_timedwrlock(pthread_rwlock_t *rwlock,
                               const struct timespec *abstime);
int pthread_rwlock_clockwrlock(pthread_rwlock_t *rwlock, clockid_t clock_id,
                               const struct timespec *abstime);
int pthread_rwlock_unlock(pthread_rwlock_t *rwlock);

int pthread_rwlockattr_init(pthread_rwlockattr_t *attr);
int pthread_rwlockattr_destroy(pthread_rwlockattr_t *attr);
int pthread_rwlockattr_setpshared(pthread_rwlockattr_t *attr, int pshared);
int pthread_rwlockattr_getpshared(const pthread_rwlockattr_t *attr,
                                  int *pshared);

/* --- once / keys --- */
int pthread_once(pthread_once_t *once_control, void (*init_routine)(void));
int pthread_key_create(pthread_key_t *key, void (*destructor)(void *));
int pthread_key_delete(pthread_key_t key);
void *pthread_getspecific(pthread_key_t key);
int pthread_setspecific(pthread_key_t key, const void *value);

/* --- cleanup handlers (macro form, as POSIX permits) --- */
struct __pthread_cleanup_buffer {
  void (*__routine)(void *);
  void *__arg;
  struct __pthread_cleanup_buffer *__prev;
};
void __pthread_cleanup_push(struct __pthread_cleanup_buffer *buffer,
                            void (*routine)(void *), void *arg);
void __pthread_cleanup_pop(struct __pthread_cleanup_buffer *buffer,
                           int execute);

#define pthread_cleanup_push(routine, arg)                                     \
  do {                                                                         \
    struct __pthread_cleanup_buffer __cleanup_buffer;                          \
    __pthread_cleanup_push(&__cleanup_buffer, (routine), (arg))

#define pthread_cleanup_pop(execute)                                           \
  __pthread_cleanup_pop(&__cleanup_buffer, (execute));                         \
  }                                                                            \
  while (0)

#ifdef __cplusplus
}
#endif
#endif
