//===-- WinCE internal mutex ------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The platform Mutex for LIBC_THREAD_MODE_PLATFORM on WinCE (stage
// L4): a lazily materialised CRITICAL_SECTION.  This is what makes
// File/stdio/atexit locking real when the thread mode switches from
// SINGLE to PLATFORM.  CRITICAL_SECTION is recursive for the owning
// thread, so internal code that re-enters a lock it already holds
// (which the SINGLE no-op mutex silently allowed) keeps working;
// lock/unlock counts must still balance.  The constructor is
// constexpr and materialisation is a CAS state machine, so static
// Mutex objects need no dynamic initialisation (no INIT_ONCE).
//
// Recursive/error-checking bookkeeping is not duplicated here: the
// public pthread_mutex_t layer (pthread_impl.cpp) owns that, and
// internal users only lock/unlock/try_lock.

#ifndef LLVM_LIBC_SRC___SUPPORT_THREADS_WINCE_MUTEX_H
#define LLVM_LIBC_SRC___SUPPORT_THREADS_WINCE_MUTEX_H

#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/macros/attributes.h"
#include "src/__support/macros/config.h"
#include "src/__support/threads/mutex_common.h"

#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {

class Mutex {
  // 0 = not materialised, 1 = materialising, 2 = ready.
  volatile int32_t state;
  wince::CRITICAL_SECTION cs;
  bool recursive;
  bool error_checking;

  LIBC_INLINE void materialise() {
    if (state == 2)
      return;
    if (::InterlockedCompareExchange(&state, 1, 0) == 0) {
      ::InitializeCriticalSection(&cs);
      ::InterlockedExchange(&state, 2);
    } else {
      while (state != 2)
        ::Sleep(1);
    }
  }

public:
  LIBC_INLINE constexpr Mutex(bool /*is_priority_inherit*/,
                              bool is_recursive, bool /*is_robust*/,
                              bool /*is_pshared*/,
                              bool is_error_checking = false)
      : state(0), cs{}, recursive(is_recursive),
        error_checking(is_error_checking) {}

  LIBC_INLINE static MutexError init(Mutex *lock) {
    lock->materialise();
    return MutexError::NONE;
  }
  LIBC_INLINE static MutexError destroy(Mutex *lock) {
    if (lock->state == 2) {
      ::DeleteCriticalSection(&lock->cs);
      ::InterlockedExchange(&lock->state, 0);
    }
    return MutexError::NONE;
  }

  LIBC_INLINE MutexError lock() {
    materialise();
    ::EnterCriticalSection(&cs);
    return MutexError::NONE;
  }
  LIBC_INLINE MutexError try_lock() {
    materialise();
    return ::TryEnterCriticalSection(&cs) ? MutexError::NONE
                                           : MutexError::BUSY;
  }
  LIBC_INLINE MutexError unlock() {
    ::LeaveCriticalSection(&cs);
    return MutexError::NONE;
  }
  LIBC_INLINE MutexError reset() { return MutexError::NONE; }
  LIBC_INLINE bool is_robust() const { return false; }
  LIBC_INLINE bool is_recursive() const { return recursive; }
  LIBC_INLINE bool is_error_checking() const { return error_checking; }
};

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_THREADS_WINCE_MUTEX_H
