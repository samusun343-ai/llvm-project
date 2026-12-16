//===-- WinCE pthread implementation interface ------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L4 (design/libc-migration.md): the libc-min pthread layer
// ported into the OS layer.  The public entrypoints in
// src/pthread/wince/ and src/sched/wince/ are thin wrappers over
// these functions; semantics are documented in pthread_impl.cpp and
// design/pthread.md.  Types are the generated public types, whose
// WinCE layouts are the libc-min ABI (see llvm-libc-types/).

#ifndef LLVM_LIBC_SRC___SUPPORT_THREADS_WINCE_PTHREAD_IMPL_H
#define LLVM_LIBC_SRC___SUPPORT_THREADS_WINCE_PTHREAD_IMPL_H

#include "src/__support/macros/config.h"

#include <pthread.h>
#include <sched.h>
#include <stddef.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace pthread_impl {

// Register the main thread's stack range with emutls.  Called from
// __wince_libc_init through the weak __wince_pthread_init_main hook.
void pthread_init_main();

int pthread_create(::pthread_t *__restrict thread, const ::pthread_attr_t *__restrict attr, ::__pthread_start_t func, void * arg);
int pthread_join(::pthread_t thread, void ** retval);
int pthread_detach(::pthread_t thread);
[[noreturn]] void pthread_exit(void *retval);
::pthread_t pthread_self(void);
int pthread_equal(::pthread_t t1, ::pthread_t t2);
int pthread_getcpuclockid(::pthread_t thread, ::clockid_t * clock_id);
int pthread_atfork(::__atfork_callback_t prepare, ::__atfork_callback_t parent, ::__atfork_callback_t child);
int pthread_getattr_np(::pthread_t thread, ::pthread_attr_t * attr);
int pthread_getname_np(::pthread_t thread, char * name, size_t len);
int pthread_setname_np(::pthread_t thread, const char * name);
::pthread_id_np_t pthread_getthreadid_np(void);
int pthread_getunique_np(const ::pthread_t *__restrict thread, ::pthread_id_np_t *__restrict id);
// Deferred cancellation: cancel_pending is acted on at
// pthread_testcancel and at the sleep/sem_wait points in ext.cpp.
// Asynchronous cancellation is recorded but delivered the same
// way (there is no safe way to interrupt another thread here).
int pthread_cancel(::pthread_t thread);
void pthread_testcancel(void);
int pthread_setcancelstate(int state, int *oldstate);
int pthread_setcanceltype(int type, int *oldtype);
int pthread_kill(::pthread_t thread, int sig);
// Deliver signals queued by pthread_kill to this thread.
void pthread_deliver_pending(void);
int pthread_attr_init(::pthread_attr_t * attr);
int pthread_attr_destroy(::pthread_attr_t * attr);
int pthread_attr_setdetachstate(::pthread_attr_t * attr, int detachstate);
int pthread_attr_getdetachstate(const ::pthread_attr_t * attr, int * detachstate);
int pthread_attr_setstacksize(::pthread_attr_t * attr, size_t stacksize);
int pthread_attr_getstacksize(const ::pthread_attr_t * attr, size_t * stacksize);
int pthread_attr_setguardsize(::pthread_attr_t * attr, size_t guardsize);
int pthread_attr_getguardsize(const ::pthread_attr_t * attr, size_t * guardsize);
int pthread_attr_setinheritsched(::pthread_attr_t * attr, int inheritsched);
int pthread_attr_getinheritsched(const ::pthread_attr_t * attr, int * inheritsched);
int pthread_attr_setschedpolicy(::pthread_attr_t * attr, int policy);
int pthread_attr_getschedpolicy(const ::pthread_attr_t * attr, int * policy);
int pthread_attr_setschedparam(::pthread_attr_t *__restrict attr, const ::sched_param *__restrict param);
int pthread_attr_getschedparam(const ::pthread_attr_t *__restrict attr, ::sched_param *__restrict param);
int pthread_attr_setscope(::pthread_attr_t * attr, int scope);
int pthread_attr_getscope(const ::pthread_attr_t * attr, int * scope);
int pthread_attr_setstack(::pthread_attr_t * attr, void * stackaddr, size_t stacksize);
int pthread_attr_getstack(const ::pthread_attr_t *__restrict attr, void **__restrict stackaddr, size_t *__restrict stacksize);
int pthread_mutex_init(::pthread_mutex_t *__restrict mutex, const ::pthread_mutexattr_t *__restrict attr);
int pthread_mutex_destroy(::pthread_mutex_t * mutex);
int pthread_mutex_lock(::pthread_mutex_t * mutex);
int pthread_mutex_trylock(::pthread_mutex_t * mutex);
int pthread_mutex_timedlock(::pthread_mutex_t *__restrict mutex, const ::timespec *__restrict abstime);
int pthread_mutex_clocklock(::pthread_mutex_t *__restrict mutex, ::clockid_t clock_id, const ::timespec *__restrict abstime);
int pthread_mutex_unlock(::pthread_mutex_t * mutex);
int pthread_mutexattr_init(::pthread_mutexattr_t * attr);
int pthread_mutexattr_destroy(::pthread_mutexattr_t * attr);
int pthread_mutexattr_settype(::pthread_mutexattr_t * attr, int type);
int pthread_mutexattr_gettype(const ::pthread_mutexattr_t * attr, int * type);
int pthread_mutexattr_setpshared(::pthread_mutexattr_t * attr, int pshared);
int pthread_mutexattr_getpshared(const ::pthread_mutexattr_t * attr, int * pshared);
int pthread_mutexattr_setrobust(::pthread_mutexattr_t * attr, int robust);
int pthread_mutexattr_getrobust(const ::pthread_mutexattr_t * attr, int * robust);
int pthread_cond_init(::pthread_cond_t *__restrict cond, const ::pthread_condattr_t *__restrict attr);
int pthread_cond_destroy(::pthread_cond_t * cond);
int pthread_cond_wait(::pthread_cond_t *__restrict cond, ::pthread_mutex_t *__restrict mutex);
int pthread_cond_timedwait(::pthread_cond_t *__restrict cond, ::pthread_mutex_t *__restrict mutex, const ::timespec *__restrict abstime);
int pthread_cond_clockwait(::pthread_cond_t *__restrict cond, ::pthread_mutex_t *__restrict mutex, ::clockid_t clock_id, const ::timespec *__restrict abstime);
int pthread_cond_signal(::pthread_cond_t * cond);
int pthread_cond_broadcast(::pthread_cond_t * cond);
int pthread_condattr_init(::pthread_condattr_t * attr);
int pthread_condattr_destroy(::pthread_condattr_t * attr);
int pthread_condattr_setpshared(::pthread_condattr_t * attr, int pshared);
int pthread_condattr_getpshared(const ::pthread_condattr_t * attr, int * pshared);
int pthread_condattr_setclock(::pthread_condattr_t * attr, ::clockid_t clock_id);
int pthread_condattr_getclock(const ::pthread_condattr_t * attr, ::clockid_t * clock_id);
int pthread_rwlock_init(::pthread_rwlock_t * rwlock, const ::pthread_rwlockattr_t *__restrict attr);
int pthread_rwlock_destroy(::pthread_rwlock_t * rwlock);
int pthread_rwlock_rdlock(::pthread_rwlock_t * rwlock);
int pthread_rwlock_tryrdlock(::pthread_rwlock_t * rwlock);
int pthread_rwlock_timedrdlock(::pthread_rwlock_t *__restrict rwlock, const ::timespec *__restrict abstime);
int pthread_rwlock_clockrdlock(::pthread_rwlock_t *__restrict rwlock, ::clockid_t clock_id, const ::timespec *__restrict abstime);
int pthread_rwlock_wrlock(::pthread_rwlock_t * rwlock);
int pthread_rwlock_trywrlock(::pthread_rwlock_t * rwlock);
int pthread_rwlock_timedwrlock(::pthread_rwlock_t *__restrict rwlock, const ::timespec *__restrict abstime);
int pthread_rwlock_clockwrlock(::pthread_rwlock_t *__restrict rwlock, ::clockid_t clock_id, const ::timespec *__restrict abstime);
int pthread_rwlock_unlock(::pthread_rwlock_t * rwlock);
int pthread_rwlockattr_init(::pthread_rwlockattr_t * attr);
int pthread_rwlockattr_destroy(::pthread_rwlockattr_t * attr);
int pthread_rwlockattr_setpshared(::pthread_rwlockattr_t * attr, int pshared);
int pthread_rwlockattr_getpshared(const ::pthread_rwlockattr_t * attr, int * pshared);
int pthread_rwlockattr_setkind_np(::pthread_rwlockattr_t * attr, int pref);
int pthread_rwlockattr_getkind_np(const ::pthread_rwlockattr_t *__restrict attr, int *__restrict pref);
int pthread_once(::pthread_once_t * once_control, ::__pthread_once_func_t init_routine);
int pthread_key_create(::pthread_key_t * key, ::__pthread_tss_dtor_t destructor);
int pthread_key_delete(::pthread_key_t key);
void * pthread_getspecific(::pthread_key_t key);
int pthread_setspecific(::pthread_key_t key, const void * value);
void __pthread_cleanup_push(::__pthread_cleanup_buffer * buffer, ::__pthread_tss_dtor_t routine, void * arg);
void __pthread_cleanup_pop(::__pthread_cleanup_buffer * buffer, int execute);
int pthread_spin_init(::pthread_spinlock_t * lock, int pshared);
int pthread_spin_destroy(::pthread_spinlock_t * lock);
int pthread_spin_lock(::pthread_spinlock_t * lock);
int pthread_spin_trylock(::pthread_spinlock_t * lock);
int pthread_spin_unlock(::pthread_spinlock_t * lock);
int pthread_barrier_init(::pthread_barrier_t *__restrict barrier, const ::pthread_barrierattr_t *__restrict attr, unsigned count);
int pthread_barrier_wait(::pthread_barrier_t * barrier);
int pthread_barrier_destroy(::pthread_barrier_t * barrier);
int pthread_barrierattr_init(::pthread_barrierattr_t * attr);
int pthread_barrierattr_destroy(::pthread_barrierattr_t * attr);
int pthread_barrierattr_getpshared(const ::pthread_barrierattr_t * attr, int * pshared);
int pthread_barrierattr_setpshared(::pthread_barrierattr_t * attr, int pshared);
int sched_yield(void);
int sched_get_priority_max(int policy);
int sched_get_priority_min(int policy);

} // namespace pthread_impl
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_THREADS_WINCE_PTHREAD_IMPL_H
