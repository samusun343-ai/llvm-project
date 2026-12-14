//===-- msvc_init_thread.cpp - magic statics (WinCE MSVC ABI) --*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Thread-safe function-local static initialization runtime
// (stage E4 of design/msvc-eh-rtti.md) for the Microsoft C++
// ABI flavour.  clang emits this protocol around every
// dynamically initialized function-local static (MicrosoftCXXABI::
// EmitGuardedInit, identical in shape to desktop MSVC):
//
//   if (guard > _Init_thread_epoch) {   // unordered guard load
//     _Init_thread_header(&guard);
//     if (guard == -1) {
//       ... initialize the object ...;  // abort cleanup on throw
//       _Init_thread_footer(&guard);
//     }
//   }
//
// Guard states (guard itself is zero-initialized by codegen):
//   0         initialization not started
//   -1        a thread is initializing now (owner below)
//   otherwise initialized; the value is the global epoch at
//             completion
// Epochs count up from INT_MIN.  _Init_thread_epoch is
// per-thread and starts at INT_MIN, and the global epoch
// likewise, so the first access in any thread takes the slow
// path (guard 0 or a completed guard, both > INT_MIN);
// header/footer then raise the thread's epoch to the current
// global epoch, after which every guard completed so far
// passes the inline check (guard <= epoch).  An unstarted
// guard (0) stays greater than any epoch a thread can hold
// until 2^31 initializations have completed, so it always
// slow-paths; a guard completed later carries a larger epoch
// than a stale thread holds, so that thread slow-paths once
// and header returns without initializing.  This is the same
// numbering desktop MSVC uses, which also keeps -1 free as
// the initializing marker.
//
// Synchronization is one process-wide CRITICAL_SECTION plus
// one manual-reset event, both from coredll (wince_api.h);
// there is no condition variable or SRW lock on this device.
// Waiters reset the event under the critical section before
// waiting and footer/abort set it after changing the guard,
// so no wakeup is lost between the check and the wait; the
// wait still carries a short timeout because a waiter for a
// different guard may reset the shared event after a footer
// set it, which would otherwise strand the first waiter.
// The timeout bounds that case to one recheck interval.
//
// This TU is compiled with -fno-ms-tls-guards: _Init_thread_
// epoch has a constant initializer, so accessing it must not
// emit the __tls_guard check (that would drag the dynamic-TLS
// runtime and pthread into every program with a magic static,
// and the inline epoch load in user code has no guard check
// either).  TLS itself is emulated (emutls) as everywhere on
// WinCE.  Threads never registered with emutls share the
// default context and therefore one epoch slot; the protocol
// stays correct for them, only the fast path is shared.
//
// Deviations and limits, documented rather than hidden:
//   * Recursive initialization of the same static (the
//     initializer re-enters its own function) is undefined
//     behaviour; desktop MSVC deadlocks.  Here the owner
//     table detects it and terminate()s instead of wedging
//     the process, which matters on a device with no console.
//     The table holds 64 concurrent initializations; beyond
//     that, recursion detection (only) is skipped.
//   * If the initializing thread exits without footer/abort
//     (ExitThread inside the initializer), waiters block
//     forever.  Same exposure as desktop MSVC.
//   * The global epoch is a 32-bit counter incremented per
//     completed initialization; it wraps after 2^31 of them.
//   * The runtime is statically linked per image, so guard
//     and epoch state are per-image exactly as with the
//     exception runtime: a magic static in a DLL is guarded
//     by that DLL's copy.  Mixing copies across images for
//     one guard is unsupported.
//   * The inline fast path has no acquire barrier (that is
//     the codegen contract, same as desktop ARM MSVC).
//     Footer issues a compiler barrier before publishing the
//     guard under the critical section, and contended
//     waiters synchronize through that lock; on the
//     single-core ARMv5 target the remaining fast-path
//     ordering is the hardware's.
//
//===----------------------------------------------------------------------===//

#include "wince_api.h"

// std::terminate under its Microsoft-ABI name, defined in
// msvc_terminate.cpp unless the program provides its own.
void terminate();

// The initializer makes this a definition; a bare extern "C"
// thread_local declaration would not emit the emutls control
// variable (__emutls_v._Init_thread_epoch).
extern "C" thread_local int _Init_thread_epoch;
thread_local int _Init_thread_epoch = -2147483647 - 1;

namespace {

// ---- lazy one-time setup of the lock and event --------------------------

WINCE_CRITICAL_SECTION g_lock;
HANDLE g_event; // manual-reset, may stay null if creation fails
volatile int32_t g_setup_state; // 0 = not started, 1 = in progress, 2 = done

void ensure_setup() {
  if (g_setup_state == 2)
    return;
  if (InterlockedCompareExchange(&g_setup_state, 1, 0) == 0) {
    InitializeCriticalSection(&g_lock);
    // Initially reset: waiters reset before waiting anyway,
    // and footer/abort set it on every state change.
    g_event = CreateEventW(nullptr, /*manual_reset=*/1,
                           /*initial_state=*/0, nullptr);
    InterlockedExchange(&g_setup_state, 2);
    return;
  }
  while (g_setup_state != 2)
    Sleep(0);
}

// ---- in-progress owner table (recursion detection) ----------------------

struct Owner {
  int *guard;
  int *epoch_slot; // &_Init_thread_epoch identifies the thread
};

const int kMaxOwners = 64;
Owner g_owners[kMaxOwners]; // guarded by g_lock

void record_owner(int *guard) {
  for (int i = 0; i < kMaxOwners; ++i) {
    if (!g_owners[i].guard) {
      g_owners[i].guard = guard;
      g_owners[i].epoch_slot = &_Init_thread_epoch;
      return;
    }
  }
  // Table full: initialization still proceeds, only the
  // recursion check for this guard is unavailable.
}

void clear_owner(int *guard) {
  for (int i = 0; i < kMaxOwners; ++i) {
    if (g_owners[i].guard == guard) {
      g_owners[i].guard = nullptr;
      g_owners[i].epoch_slot = nullptr;
      return;
    }
  }
}

bool owned_by_self(int *guard) {
  for (int i = 0; i < kMaxOwners; ++i) {
    if (g_owners[i].guard == guard)
      return g_owners[i].epoch_slot == &_Init_thread_epoch;
  }
  return false;
}

// ---- shared state --------------------------------------------------------

int g_global_epoch = -2147483647 - 1; // guarded by g_lock

void wake_waiters() {
  if (g_event)
    EventModify(g_event, WINCE_EVENT_SET);
}

} // namespace

extern "C" void _Init_thread_header(int *guard) {
  ensure_setup();
  for (;;) {
    EnterCriticalSection(&g_lock);
    if (*guard == 0) {
      // This thread initializes.  The caller checks
      // guard == -1 after return and runs the initializer
      // outside the lock, so nested initialization of other
      // statics (and contention on this one) proceeds.
      *guard = -1;
      record_owner(guard);
      LeaveCriticalSection(&g_lock);
      return;
    }
    if (*guard != -1) {
      // Already initialized; publish that fact to this
      // thread's epoch so the inline check passes from now
      // on, for this and every earlier-completed guard.
      _Init_thread_epoch = g_global_epoch;
      LeaveCriticalSection(&g_lock);
      return;
    }
    // *guard == -1: another thread (or this one) is inside
    // the initializer.
    if (owned_by_self(guard)) {
      LeaveCriticalSection(&g_lock);
      terminate(); // recursive initialization, see header
    }
    if (g_event)
      EventModify(g_event, WINCE_EVENT_RESET);
    LeaveCriticalSection(&g_lock);
    if (g_event)
      WaitForSingleObject(g_event, 5);
    else
      Sleep(1);
  }
}

extern "C" void _Init_thread_footer(int *guard) {
  ensure_setup();
  // The object's construction must be visible before the
  // guard value that lets other threads skip initialization.
  // A compiler barrier plus the critical section below is
  // enough on the single-core ARMv5 target (no store
  // reordering is observable between threads on one core,
  // and contended waiters synchronize through the lock).
  // __atomic_thread_fence would lower to a __sync_synchronize
  // libcall on ARMv5TE, dragging a compiler-rt dependency
  // into every program with a magic static, including
  // -nostdlib ones; the inline guard load already needs
  // __atomic_load_4 from builtins in a sysroot link, but the
  // runtime itself stays free of atomic libcalls.
  __asm__ volatile("" ::: "memory");
  EnterCriticalSection(&g_lock);
  *guard = ++g_global_epoch;
  _Init_thread_epoch = g_global_epoch;
  clear_owner(guard);
  wake_waiters();
  LeaveCriticalSection(&g_lock);
}

extern "C" void _Init_thread_abort(int *guard) {
  ensure_setup();
  EnterCriticalSection(&g_lock);
  // The initializer threw: back to not-started so the next
  // access (possibly a current waiter) retries from scratch.
  *guard = 0;
  clear_owner(guard);
  wake_waiters();
  LeaveCriticalSection(&g_lock);
}
