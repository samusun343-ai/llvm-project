//===-- WinCE pthread implementation ----------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L4 of the libc-min -> LLVM libc migration
// (design/libc-migration.md, design/pthread.md).  This is the
// libc-min pthread layer ported into the OS layer; the public
// entrypoints in src/pthread/wince/ and src/sched/wince/ are thin
// wrappers over the functions here.  Summary of the semantics, which
// are unchanged from libc-min:
//
//   - Mutex: CRITICAL_SECTION (recursive on WinCE) + owner/count.
//     NORMAL therefore behaves as recursive; ERRORCHECK returns
//     EDEADLK on relock.  Static initializers materialise lazily
//     through a CAS state machine (no INIT_ONCE on the device).
//   - Condvar / rwlock: FIFO queue of waiters, each waiting on its
//     own manual-reset event.  No stolen or lost wakeups; a timeout
//     racing a signal is resolved under the internal lock (granted
//     wins).  Cost is one CreateEventW/CloseHandle per wait.
//   - Once: CAS state machine, waiters spin with Sleep.
//   - Keys: fixed table with generation counters; values live in the
//     thread descriptor.  Destructors run in up to
//     PTHREAD_DESTRUCTOR_ITERATIONS rounds at thread exit, before
//     emutls unregistration, so C++ thread_local destructors (which
//     libc++abi registers through a pthread key) can still touch
//     thread_local storage.
//   - Thread identity is the stack range (no GetCurrentThreadId, no
//     TlsAlloc): the trampoline determines the extent with
//     VirtualQuery's allocation walk, falls back to a stack-size
//     estimate, registers the range with emutls, and unregisters on
//     exit.  pthread_self() finds the descriptor whose registered
//     range contains the current stack pointer.  The main thread is
//     registered from __wince_libc_init through the weak
//     __wince_pthread_init_main hook, so programs that never use
//     pthread do not pull this object (or its coredll imports) in.
//
//===----------------------------------------------------------------------===//

#include "src/__support/threads/wince/pthread_impl.h"

#include "hdr/errno_macros.h"
#include "hdr/pthread_macros.h"
#include "hdr/signal_macros.h"
#include "src/signal/raise.h"
#include "hdr/sched_macros.h"
#include "hdr/time_macros.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/contracts.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/time/clock_gettime.h"

#include <stddef.h>
#include <stdint.h>

extern "C" int *__errno_location(void);

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace pthread_impl {

// The descriptor type behind ::pthread_t.  Defined here, not in a
// header: only this translation unit ever dereferences it.
struct DescriptorBase {
  HANDLE handle;
  HANDLE done_event; // manual-reset, set when result is published
  DWORD tid;
  void *(*start)(void *);
  void *arg;
  void *result;
  int detached;
  int finished;
  int is_main;
  volatile int32_t refcount; // creator reference + thread reference
  void *emutls_handle;
  uintptr_t stack_low;
  uintptr_t stack_high;
  size_t stack_size;
  void *key_values[PTHREAD_KEYS_MAX];
  unsigned int key_gens[PTHREAD_KEYS_MAX];
  ::__pthread_cleanup_buffer *cleanup_top;
  char name[16];
  volatile int32_t cancel_pending;
  int cancel_state; // 0 = enabled, 1 = disabled
  int cancel_type;  // 0 = deferred, 1 = asynchronous (wait-interrupting)
  volatile uint32_t kill_pending; // bit (sig-1), sig < 32
  ::__wince_pthread *next;
};

} // namespace pthread_impl
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

// ::pthread_t is a pointer to this type (see __thread_type.h); the
// definition above is the same type through the alias below.
struct __wince_pthread : LIBC_NAMESPACE::wince::pthread_impl::DescriptorBase {};

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace pthread_impl {

using Descriptor = ::__wince_pthread;

/* Registration diagnostics (libc-l4 tls hang): [0]=exact-extent
 * registrations, [1]=estimate, [2]=minimal window, [3]=gave up
 * unregistered, [4]=main registered, [5..6]=main range,
 * [7..8]=last child range, [9]=query_stack_extent ok, [10]=failed. */
extern "C" volatile unsigned __wince_pthread_debug[16] = {};

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

/* The sysroot stdint.h is the 32-bit target's; use the compiler's
 * real pointer-sized integer so this file also compiles correctly
 * in the host functional test (64-bit pointers). */
typedef __UINTPTR_TYPE__ stack_addr_t;

#define WAIT_OBJECT_0 0u
#define WAIT_TIMEOUT 258u
#define WAIT_FAILED 0xFFFFFFFFu

static stack_addr_t current_sp(void) {
  return reinterpret_cast<stack_addr_t>(__builtin_frame_address(0));
}

/* Registry / key-table lock, lazily initialised like malloc's. */
static CRITICAL_SECTION registry_lock;
static volatile int32_t registry_lock_state; /* 0=uninit 1=initing 2=ready */

static void lock_registry(void) {
  if (registry_lock_state != 2) {
    if (InterlockedCompareExchange(&registry_lock_state, 1, 0) == 0) {
      InitializeCriticalSection(&registry_lock);
      InterlockedExchange(&registry_lock_state, 2);
    } else {
      while (registry_lock_state != 2)
        Sleep(1);
    }
  }
  EnterCriticalSection(&registry_lock);
}
static void unlock_registry(void) { LeaveCriticalSection(&registry_lock); }

/* Claim a lazy-initialisation state word: 0 (static initializer) or
 * 3 (destroyed) -> 1 (materialising).  Returns 1 when the caller won
 * and must finish materialisation then store 2; 0 when already ready
 * (2); -1 when destroyed and the caller did not allow revival.
 * Spins while another thread materialises. */
static int claim_state(volatile unsigned int *state, int allow_revive) {
  for (;;) {
    unsigned int s = *state;
    if (s == 2)
      return 0;
    if (s == 1) {
      Sleep(1);
      continue;
    }
    if (s == 3 && !allow_revive)
      return -1;
    if (InterlockedCompareExchange(reinterpret_cast<volatile int32_t *>(state), 1,
                                   (int32_t)s) == (int32_t)s)
      return 1;
  }
}

static void publish_state(volatile unsigned int *state, unsigned int value) {
  InterlockedExchange(reinterpret_cast<volatile int32_t *>(state), (int32_t)value);
}

/* Milliseconds from now until abstime on the given clock, rounded
 * up; 0 when already past, -1 on a bad clock/timespec. */
static int64_t ms_until(::clockid_t clock_id, const ::timespec *abstime) {
  if (abstime->tv_nsec < 0 || abstime->tv_nsec >= 1000000000L)
    return -1;
  ::timespec now;
  if (!internal::clock_gettime(clock_id, &now).has_value())
    return -1;
  int64_t sec = (int64_t)abstime->tv_sec - (int64_t)now.tv_sec;
  int64_t nsec = (int64_t)abstime->tv_nsec - (int64_t)now.tv_nsec;
  if (sec < 0 || (sec == 0 && nsec <= 0))
    return 0;
  int64_t ms = sec * 1000 + nsec / 1000000;
  if (nsec % 1000000 > 0)
    ms += 1; /* never wake before the deadline */
  return ms < 0 ? 0 : ms;
}

static ::pthread_t self_descriptor(void);
void pthread_testcancel(void);
// Asynchronous cancellation check: exits the thread when a
// cancel is pending, enabled, and asynchronous.  Deferred
// cancellation is acted on only at pthread_testcancel points.
// There is no verified SuspendThread/GetThreadContext in the
// coredll import set, so a thread in a pure busy loop with no
// wait/point cannot be interrupted safely; every wait in this
// layer (mutex/cond/rwlock/join/spin/sleep/sem) polls this.
static void cancel_check_async(void) {
  Descriptor *self = self_descriptor();
  if (self != nullptr && self->cancel_pending &&
      self->cancel_state == 0 && self->cancel_type == 1)
    pthread_testcancel();
}
constexpr int WAIT_CANCELED = -2;

/* Wait on an event until an absolute deadline (abstime nullptr waits
 * forever).  Returns 0 when signalled, ETIMEDOUT, or EINVAL. */
static int wait_event_until(HANDLE event, ::clockid_t clock_id,
                            const ::timespec *abstime) {
  for (;;) {
    Descriptor *self = self_descriptor();
    if (self != nullptr && self->cancel_pending &&
        self->cancel_state == 0 && self->cancel_type == 1)
      return WAIT_CANCELED;
    int64_t ms = abstime != nullptr ? ms_until(clock_id, abstime) : 10;
    if (abstime != nullptr && ms < 0)
      return EINVAL;
    DWORD chunk = ms > 10 ? 10 : static_cast<DWORD>(ms);
    DWORD rc = WaitForSingleObject(event, chunk);
    if (rc == WAIT_OBJECT_0)
      return 0;
    if (rc != WAIT_TIMEOUT)
      return EINVAL;
    if (abstime != nullptr && ms <= 10)
      return ETIMEDOUT;
  }
}

/* ------------------------------------------------------------------ */
/* Thread descriptors                                                  */
/* ------------------------------------------------------------------ */

// (Descriptor definition: see the top of this file.)

static Descriptor main_thread; // zero-initialised; is_main/refcount set in pthread_init_main
/* Shared descriptor for threads not created by pthread_create and
 * not recognisable as the main thread.  They also share the default
 * emutls context; see pthread.h. */
static Descriptor foreign_thread; // zero-initialised
static Descriptor *thread_list; /* created threads only */

static ::pthread_t self_descriptor(void) {
  stack_addr_t sp = current_sp();
  lock_registry();
  for (Descriptor *t = thread_list; t != nullptr; t = t->next) {
    if (t->stack_low != 0 && sp >= t->stack_low && sp < t->stack_high) {
      unlock_registry();
      return t;
    }
  }
  unlock_registry();
  if (main_thread.stack_low != 0) {
    if (sp >= main_thread.stack_low && sp < main_thread.stack_high)
      return &main_thread;
    return &foreign_thread;
  }
  /* Main stack extent unknown (VirtualQuery unavailable at init):
   * an unregistered stack is assumed to be the main thread.  A
   * foreign CreateThread thread then shares the main descriptor,
   * which is the documented unregistered-thread limitation. */
  return &main_thread;
}

::pthread_t pthread_self(void) { return self_descriptor(); }

int pthread_equal(::pthread_t t1, ::pthread_t t2) { return t1 == t2; }

int pthread_getcpuclockid(::pthread_t thread, ::clockid_t *clock_id) {
  if (thread == nullptr || clock_id == nullptr)
    return EINVAL;
  /* time.c maps CLOCK_THREAD_CPUTIME_ID onto monotonic elapsed. */
  *clock_id = CLOCK_THREAD_CPUTIME_ID;
  return 0;
}

/* ------------------------------------------------------------------ */
/* Stack extent determination + emutls registration                    */
/* ------------------------------------------------------------------ */

/* Walk the VirtualQuery allocation containing sp.  The stack is one
 * allocation (reserve + guard + commit regions share an
 * AllocationBase), so [allocation_base, end of last region with the
 * same base) is the exact extent the stack can ever occupy, which
 * is what emutls registration needs: deep recursion must not fall
 * out of the range, and no other thread's stack may fall into it.
 * Returns 0 when the result looks implausible (layout differs from
 * the Win32 contract, stack not its own allocation, ...); the
 * caller then falls back to an estimate. */
static int query_stack_extent(stack_addr_t sp, stack_addr_t *low, stack_addr_t *high) {
  /* Slack after each struct: if the OS ever writes more than the
   * dwLength it was given (layout larger than the Win32 contract
   * form declared in crt/wince_api.h), the overflow lands in the
   * slack instead of the saved registers.  The length passed is
   * still sizeof the struct. */
  struct {
    MEMORY_BASIC_INFORMATION mbi;
    unsigned char slack[64];
  } buf;
  if (VirtualQuery(reinterpret_cast<const void *>(sp), &buf.mbi, sizeof(buf.mbi)) !=
      sizeof(buf.mbi))
    return 0;
  stack_addr_t alloc = reinterpret_cast<stack_addr_t>(buf.mbi.allocation_base);
  stack_addr_t base = reinterpret_cast<stack_addr_t>(buf.mbi.base_address);
  if (alloc == 0 || alloc > sp || base > sp || buf.mbi.region_size == 0 ||
      buf.mbi.region_size > 64u * 1024u * 1024u)
    return 0;
  stack_addr_t end = base + buf.mbi.region_size;
  if (end <= sp || end < base)
    return 0;
  /* Bounded walk: a stack allocation has a handful of regions
   * (reserve/guard/commit).  The cap keeps a pathological
   * VirtualQuery answer (tiny regions, same allocation base
   * forever) from turning startup into an unbounded scan; on
   * hitting it the caller falls back to the estimate. */
  int iter = 0;
  for (;; ++iter) {
    if (iter >= 4096)
      return 0; /* pathological region count; use the estimate */
    struct {
      MEMORY_BASIC_INFORMATION mbi;
      unsigned char slack[64];
    } next;
    if (VirtualQuery(reinterpret_cast<const void *>(end), &next.mbi, sizeof(next.mbi)) !=
        sizeof(next.mbi))
      break;
    if (reinterpret_cast<stack_addr_t>(next.mbi.allocation_base) != alloc ||
        reinterpret_cast<stack_addr_t>(next.mbi.base_address) != end ||
        next.mbi.region_size == 0 ||
        next.mbi.region_size > 64u * 1024u * 1024u)
      break;
    stack_addr_t new_end = end + next.mbi.region_size;
    if (new_end <= end)
      return 0; /* wrapped; not a stack allocation */
    end = new_end;
    if (end - alloc > 64u * 1024u * 1024u)
      return 0; /* not a stack allocation; do not claim it */
  }
  if (end - alloc < 4096)
    return 0;
  *low = alloc;
  *high = end;
  return 1;
}

/* Register [low, high) with emutls and record it in the descriptor.
 * On overlap the registration is refused by emutls and nullptr comes
 * back; the caller may retry with a narrower range. */
static int register_range(Descriptor *t, stack_addr_t low,
                          stack_addr_t high) {
  if (low == 0 || low >= high)
    return 0;
  void *handle = __wince_emutls_register_thread(reinterpret_cast<void *>(low), reinterpret_cast<void *>(high));
  if (handle == nullptr)
    return 0;
  t->emutls_handle = handle;
  t->stack_low = low;
  t->stack_high = high;
  return 1;
}

/* Determine and register the calling thread's stack range.
 * Preference order, most exact first:
 *   1. VirtualQuery allocation extent (exact, growth-proof).
 *   2. Estimate from the requested stack size: the trampoline runs
 *      near the top of the stack, so [sp - stack_size, sp + 64KiB).
 *      The 64KiB above covers the OS entry frames (ThreadBaseFunc
 *      and friends) whose depth is unmeasured.  If CreateThread's
 *      stack_size turns out to be a commit size with growth below
 *      it, deep recursion can fall out of this range into the
 *      default context -- the failure mode design/pthread.md calls
 *      out for QEMU measurement.
 *   3. A minimal window around sp, so at least shallow thread_local
 *      use is separated when 1 and 2 both overlapped another range.
 * If all fail the thread runs unregistered (shared default context)
 * rather than not at all; the pthread_run sample detects that. */
static void register_current_stack(Descriptor *t) {
  stack_addr_t sp = current_sp();
  /* Registration can fail transiently on overlap: the OS reuses a
   * just-exited thread's stack address range for this thread while
   * the exited thread has not unregistered yet (join used to return
   * before unregistration; a detached thread still can).  Running
   * unregistered shares the default emutls context with the main
   * thread and any other unregistered thread, and concurrent
   * first-touch thread_local access then races the shared address
   * array's realloc (libc-l4 check_tls_errno hang after earlier
   * create/join batches).  The exiting thread unregisters within
   * microseconds, so retry briefly before giving up. */
  for (int attempt = 0; attempt < 200; ++attempt) {
    stack_addr_t low, high;
    int extent_ok = query_stack_extent(sp, &low, &high);
    if (attempt == 0)
      __wince_pthread_debug[extent_ok ? 9 : 10]++;
    if (extent_ok && register_range(t, low, high)) {
      __wince_pthread_debug[0]++;
      __wince_pthread_debug[7] = (unsigned)t->stack_low;
      __wince_pthread_debug[8] = (unsigned)t->stack_high;
      return;
    }
    size_t size = t->stack_size != 0 ? t->stack_size : 256u * 1024u;
    low = sp > size ? sp - size : 4096;
    high = sp + 64u * 1024u;
    if (register_range(t, low, high)) {
      __wince_pthread_debug[1]++;
      __wince_pthread_debug[7] = (unsigned)t->stack_low;
      __wince_pthread_debug[8] = (unsigned)t->stack_high;
      return;
    }
    low = sp > 64u * 1024u ? sp - 64u * 1024u : 4096;
    high = sp + 16u * 1024u;
    if (register_range(t, low, high)) {
      __wince_pthread_debug[2]++;
      __wince_pthread_debug[7] = (unsigned)t->stack_low;
      __wince_pthread_debug[8] = (unsigned)t->stack_high;
      return;
    }
    Sleep(1);
  }
  __wince_pthread_debug[3]++;
}

void pthread_init_main() {
  main_thread.is_main = 1;
  main_thread.refcount = 1;
  foreign_thread.refcount = 1;
  /* Main thread: only the exact VirtualQuery extent is trusted, and
   * only when it is plausibly a stack (<= 8MiB).  Registering a
   * too-large range could swallow later pthread stacks and make
   * their registration fail; leaving the main thread in the default
   * context is the safe fallback (single-thread premise for main,
   * children still separated). */
  stack_addr_t sp = current_sp();
  stack_addr_t low, high;
  if (query_stack_extent(sp, &low, &high) &&
      high - low <= 8u * 1024u * 1024u &&
      register_range(&main_thread, low, high)) {
    __wince_pthread_debug[4] = 1;
    __wince_pthread_debug[5] = (unsigned)main_thread.stack_low;
    __wince_pthread_debug[6] = (unsigned)main_thread.stack_high;
  }
}

/* ------------------------------------------------------------------ */
/* sched                                                               */
/* ------------------------------------------------------------------ */

int sched_yield(void) {
  Sleep(0);
  return 0;
}

int sched_get_priority_max(int policy) {
  if (policy != SCHED_OTHER && policy != SCHED_FIFO && policy != SCHED_RR) {
    libc_errno = EINVAL;
    return -1;
  }
  return 0;
}

int sched_get_priority_min(int policy) {
  if (policy != SCHED_OTHER && policy != SCHED_FIFO && policy != SCHED_RR) {
    libc_errno = EINVAL;
    return -1;
  }
  return 0;
}

/* ------------------------------------------------------------------ */
/* Mutex                                                               */
/* ------------------------------------------------------------------ */

static int mutex_materialize(::pthread_mutex_t *mutex) {
  int claim = claim_state(&mutex->__state, 0);
  if (claim < 0)
    return EINVAL; /* destroyed */
  if (claim == 1) {
    InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&mutex->__cs));
    mutex->__owner = nullptr;
    mutex->__count = 0;
    publish_state(&mutex->__state, 2);
  }
  return 0;
}

int pthread_mutex_init(::pthread_mutex_t *mutex,
                       const ::pthread_mutexattr_t *attr) {
  if (mutex == nullptr)
    return EINVAL;
  int type = attr != nullptr ? attr->__type : PTHREAD_MUTEX_NORMAL;
  if (attr != nullptr && attr->__pshared == PTHREAD_PROCESS_SHARED)
    return ENOTSUP;
  int claim = claim_state(&mutex->__state, 1);
  if (claim == 0) {
    /* Already materialised: reinitialising a locked mutex is
     * undefined; refuse when held, otherwise recycle. */
    if (mutex->__count != 0)
      return EBUSY;
    DeleteCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&mutex->__cs));
    publish_state(&mutex->__state, 3);
    claim = claim_state(&mutex->__state, 1);
    if (claim != 1)
      return EINVAL;
  }
  mutex->__type = type;
  InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&mutex->__cs));
  mutex->__owner = nullptr;
  mutex->__count = 0;
  publish_state(&mutex->__state, 2);
  return 0;
}

int pthread_mutex_destroy(::pthread_mutex_t *mutex) {
  if (mutex == nullptr)
    return EINVAL;
  unsigned int s = mutex->__state;
  if (s == 0) {
    publish_state(&mutex->__state, 3);
    return 0;
  }
  if (s != 2)
    return EINVAL;
  if (mutex->__count != 0)
    return EBUSY;
  DeleteCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&mutex->__cs));
  publish_state(&mutex->__state, 3);
  return 0;
}

/* EnterCriticalSection is recursive for the owning thread, so after
 * it returns, __count > 0 can only mean we already owned the mutex.
 * That is what makes owner/count tracking race-free here: both are
 * only written by the thread holding the critical section. */
static int mutex_acquired(::pthread_mutex_t *mutex, ::pthread_t self) {
  if (mutex->__count != 0 && mutex->__type == PTHREAD_MUTEX_ERRORCHECK) {
    LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&mutex->__cs));
    return EDEADLK;
  }
  mutex->__owner = self;
  mutex->__count++;
  return 0;
}

int pthread_mutex_lock(::pthread_mutex_t *mutex) {
  if (mutex == nullptr)
    return EINVAL;
  int rc = mutex_materialize(mutex);
  if (rc != 0)
    return rc;
  for (;;) {
    if (TryEnterCriticalSection(
            reinterpret_cast<CRITICAL_SECTION *>(&mutex->__cs)))
      return mutex_acquired(mutex, self_descriptor());
    cancel_check_async();
    Sleep(1);
  }
}

int pthread_mutex_trylock(::pthread_mutex_t *mutex) {
  if (mutex == nullptr)
    return EINVAL;
  int rc = mutex_materialize(mutex);
  if (rc != 0)
    return rc;
  if (!TryEnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&mutex->__cs)))
    return EBUSY;
  return mutex_acquired(mutex, self_descriptor());
}

int pthread_mutex_clocklock(::pthread_mutex_t *mutex, ::clockid_t clock_id,
                            const ::timespec *abstime) {
  if (mutex == nullptr || abstime == nullptr)
    return EINVAL;
  /* CRITICAL_SECTION has no timed enter; poll with trylock.  The
   * 1ms sleep keeps this from spinning a core on the device. */
  for (;;) {
    int rc = pthread_impl::pthread_mutex_trylock(mutex);
    if (rc != EBUSY)
      return rc;
    int64_t ms = ms_until(clock_id, abstime);
    if (ms < 0)
      return EINVAL;
    if (ms == 0)
      return ETIMEDOUT;
    Sleep(ms > 1 ? 1 : 0);
  }
}

int pthread_mutex_timedlock(::pthread_mutex_t *mutex,
                            const ::timespec *abstime) {
  return pthread_impl::pthread_mutex_clocklock(mutex, CLOCK_REALTIME, abstime);
}

int pthread_mutex_unlock(::pthread_mutex_t *mutex) {
  if (mutex == nullptr)
    return EINVAL;
  if (mutex->__state != 2 || mutex->__count == 0)
    return EPERM;
  if (mutex->__owner != self_descriptor())
    return EPERM;
  mutex->__count--;
  if (mutex->__count == 0)
    mutex->__owner = nullptr;
  LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&mutex->__cs));
  return 0;
}

int pthread_mutexattr_init(::pthread_mutexattr_t *attr) {
  if (attr == nullptr)
    return EINVAL;
  attr->__type = PTHREAD_MUTEX_NORMAL;
  attr->__pshared = PTHREAD_PROCESS_PRIVATE;
  attr->__robust = PTHREAD_MUTEX_STALLED;
  return 0;
}
int pthread_mutexattr_destroy(::pthread_mutexattr_t *attr) {
  return attr == nullptr ? EINVAL : 0;
}
int pthread_mutexattr_settype(::pthread_mutexattr_t *attr, int type) {
  if (attr == nullptr || (type != PTHREAD_MUTEX_NORMAL &&
                       type != PTHREAD_MUTEX_RECURSIVE &&
                       type != PTHREAD_MUTEX_ERRORCHECK))
    return EINVAL;
  attr->__type = type;
  return 0;
}
int pthread_mutexattr_gettype(const ::pthread_mutexattr_t *attr, int *type) {
  if (attr == nullptr || type == nullptr)
    return EINVAL;
  *type = attr->__type;
  return 0;
}
int pthread_mutexattr_setpshared(::pthread_mutexattr_t *attr, int pshared) {
  if (attr == nullptr || (pshared != PTHREAD_PROCESS_PRIVATE &&
                       pshared != PTHREAD_PROCESS_SHARED))
    return EINVAL;
  attr->__pshared = pshared;
  return 0;
}
int pthread_mutexattr_getpshared(const ::pthread_mutexattr_t *attr,
                                 int *pshared) {
  if (attr == nullptr || pshared == nullptr)
    return EINVAL;
  *pshared = attr->__pshared;
  return 0;
}

/* ------------------------------------------------------------------ */
/* Waiter queue shared by condvar and rwlock                           */
/* ------------------------------------------------------------------ */

struct Waiter {
  Waiter *next;
  HANDLE event;     /* manual-reset, private to this waiter */
  ::pthread_t thread; /* rwlock: becomes writer owner when granted */
  int granted;      /* dequeued by a signaler/granter under the lock */
  int is_writer;    /* rwlock only */
};

/* All queue helpers require the owning object's internal critical
 * section to be held.  A waiter node lives on the waiting thread's
 * stack; the signaler only touches it under that lock, and the
 * waiter re-acquires the lock after waking before the node dies, so
 * the node can never be touched after its stack frame is gone. */
static void waiter_enqueue(Waiter **head,
                           Waiter **tail,
                           Waiter *w) {
  w->next = nullptr;
  if (*tail != nullptr)
    (*tail)->next = w;
  else
    *head = w;
  *tail = w;
}

static Waiter *
waiter_dequeue_head(Waiter **head,
                    Waiter **tail) {
  Waiter *w = *head;
  if (w != nullptr) {
    *head = w->next;
    if (*head == nullptr)
      *tail = nullptr;
    w->next = nullptr;
  }
  return w;
}

static void waiter_remove(Waiter **head,
                          Waiter **tail,
                          Waiter *w) {
  Waiter **link = head;
  while (*link != nullptr && *link != w)
    link = &(*link)->next;
  if (*link == w) {
    *link = w->next;
    if (*tail == w) {
      *tail = nullptr;
      for (Waiter *p = *head; p != nullptr; p = p->next)
        *tail = p;
    }
    w->next = nullptr;
  }
}

static void waiter_grant(Waiter *w) {
  w->granted = 1;
  EventModify(w->event, EVENT_SET);
}

static int waiter_init(Waiter *w, int is_writer) {
  __builtin_memset(w, 0, sizeof(*w));
  w->is_writer = is_writer;
  w->thread = self_descriptor();
  w->event = CreateEventW(nullptr, 1, 0, nullptr);
  return w->event != nullptr ? 0 : ENOMEM;
}

/* ------------------------------------------------------------------ */
/* Condition variables                                                 */
/* ------------------------------------------------------------------ */

static int cond_materialize(::pthread_cond_t *cond) {
  int claim = claim_state(&cond->__state, 0);
  if (claim < 0)
    return EINVAL;
  if (claim == 1) {
    InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));
    cond->__head = nullptr;
    cond->__tail = nullptr;
    /* __clock keeps the initializer/attr value. */
    publish_state(&cond->__state, 2);
  }
  return 0;
}

int pthread_cond_init(::pthread_cond_t *cond, const ::pthread_condattr_t *attr) {
  if (cond == nullptr)
    return EINVAL;
  if (attr != nullptr && attr->__pshared == PTHREAD_PROCESS_SHARED)
    return ENOTSUP;
  int claim = claim_state(&cond->__state, 1);
  if (claim == 0) {
    EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));
    int busy = cond->__head != nullptr;
    LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));
    if (busy)
      return EBUSY;
    DeleteCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));
    publish_state(&cond->__state, 3);
    claim = claim_state(&cond->__state, 1);
    if (claim != 1)
      return EINVAL;
  }
  cond->__clock = attr != nullptr ? attr->__clock : CLOCK_REALTIME;
  InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));
  cond->__head = nullptr;
  cond->__tail = nullptr;
  publish_state(&cond->__state, 2);
  return 0;
}

int pthread_cond_destroy(::pthread_cond_t *cond) {
  if (cond == nullptr)
    return EINVAL;
  unsigned int s = cond->__state;
  if (s == 0) {
    publish_state(&cond->__state, 3);
    return 0;
  }
  if (s != 2)
    return EINVAL;
  EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));
  int busy = cond->__head != nullptr;
  LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));
  if (busy)
    return EBUSY;
  DeleteCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));
  publish_state(&cond->__state, 3);
  return 0;
}

static int cond_wait_common(::pthread_cond_t *cond, ::pthread_mutex_t *mutex,
                            ::clockid_t clock_id,
                            const ::timespec *abstime) {
  if (cond == nullptr || mutex == nullptr)
    return EINVAL;
  int rc = cond_materialize(cond);
  if (rc != 0)
    return rc;
  if (mutex->__state != 2 || mutex->__count == 0 ||
      mutex->__owner != self_descriptor())
    return EPERM;
  if (abstime != nullptr && ms_until(clock_id, abstime) < 0)
    return EINVAL;

  Waiter waiter;
  rc = waiter_init(&waiter, 0);
  if (rc != 0)
    return rc;

  /* Enqueue before releasing the user mutex: a signaler that runs
   * after the mutex is released is guaranteed to see this waiter,
   * which is the whole lost-wakeup argument. */
  EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));
  waiter_enqueue(reinterpret_cast<Waiter **>(&cond->__head),
                 reinterpret_cast<Waiter **>(&cond->__tail), &waiter);
  LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));

  /* Fully release the user mutex, remembering recursion depth. */
  unsigned int saved_count = mutex->__count;
  mutex->__count = 0;
  mutex->__owner = nullptr;
  for (unsigned int i = 0; i < saved_count; i++)
    LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&mutex->__cs));

  int wait_rc = wait_event_until(waiter.event, clock_id, abstime);

  EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));
  if (waiter.granted) {
    /* Signalled, even if the timeout also fired: the signaler
     * already dequeued us, so reporting ETIMEDOUT would lose the
     * wakeup for everyone. */
    wait_rc = 0;
  } else {
    waiter_remove(reinterpret_cast<Waiter **>(&cond->__head),
                    reinterpret_cast<Waiter **>(&cond->__tail), &waiter);
    if (wait_rc == 0)
      wait_rc = ETIMEDOUT; /* spurious event state; treat as timeout */
  }
  LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));
  CloseHandle(waiter.event);

  /* Re-acquire the user mutex at the original recursion depth. */
  for (unsigned int i = 0; i < saved_count; i++)
    EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&mutex->__cs));
  mutex->__owner = self_descriptor();
  mutex->__count = saved_count;
  if (wait_rc == WAIT_CANCELED)
    pthread_testcancel(); // mutex reacquired first, per POSIX
  return wait_rc;
}

int pthread_cond_wait(::pthread_cond_t *cond, ::pthread_mutex_t *mutex) {
  return cond_wait_common(cond, mutex, CLOCK_REALTIME, nullptr);
}

int pthread_cond_timedwait(::pthread_cond_t *cond, ::pthread_mutex_t *mutex,
                           const ::timespec *abstime) {
  if (cond == nullptr || abstime == nullptr)
    return EINVAL;
  /* The condvar's clock was chosen at init; materialise first so a
   * static initializer's CLOCK_REALTIME is in place. */
  int rc = cond_materialize(cond);
  if (rc != 0)
    return rc;
  return cond_wait_common(cond, mutex, cond->__clock, abstime);
}

int pthread_cond_clockwait(::pthread_cond_t *cond, ::pthread_mutex_t *mutex,
                           ::clockid_t clock_id,
                           const ::timespec *abstime) {
  if (abstime == nullptr)
    return EINVAL;
  return cond_wait_common(cond, mutex, clock_id, abstime);
}

int pthread_cond_signal(::pthread_cond_t *cond) {
  if (cond == nullptr)
    return EINVAL;
  int rc = cond_materialize(cond);
  if (rc != 0)
    return rc;
  EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));
  Waiter *w =
      waiter_dequeue_head(reinterpret_cast<Waiter **>(&cond->__head),
                           reinterpret_cast<Waiter **>(&cond->__tail));
  if (w != nullptr)
    waiter_grant(w);
  LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));
  return 0;
}

int pthread_cond_broadcast(::pthread_cond_t *cond) {
  if (cond == nullptr)
    return EINVAL;
  int rc = cond_materialize(cond);
  if (rc != 0)
    return rc;
  EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));
  Waiter *w;
  while ((w = waiter_dequeue_head(reinterpret_cast<Waiter **>(&cond->__head),
                           reinterpret_cast<Waiter **>(&cond->__tail))) != nullptr)
    waiter_grant(w);
  LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&cond->__cs));
  return 0;
}

int pthread_condattr_init(::pthread_condattr_t *attr) {
  if (attr == nullptr)
    return EINVAL;
  attr->__pshared = PTHREAD_PROCESS_PRIVATE;
  attr->__clock = CLOCK_REALTIME;
  return 0;
}
int pthread_condattr_destroy(::pthread_condattr_t *attr) {
  return attr == nullptr ? EINVAL : 0;
}
int pthread_condattr_setpshared(::pthread_condattr_t *attr, int pshared) {
  if (attr == nullptr || (pshared != PTHREAD_PROCESS_PRIVATE &&
                       pshared != PTHREAD_PROCESS_SHARED))
    return EINVAL;
  attr->__pshared = pshared;
  return 0;
}
int pthread_condattr_getpshared(const ::pthread_condattr_t *attr, int *pshared) {
  if (attr == nullptr || pshared == nullptr)
    return EINVAL;
  *pshared = attr->__pshared;
  return 0;
}
int pthread_condattr_setclock(::pthread_condattr_t *attr, ::clockid_t clock_id) {
  if (attr == nullptr ||
      (clock_id != CLOCK_REALTIME && clock_id != CLOCK_MONOTONIC))
    return EINVAL;
  attr->__clock = clock_id;
  return 0;
}
int pthread_condattr_getclock(const ::pthread_condattr_t *attr,
                              ::clockid_t *clock_id) {
  if (attr == nullptr || clock_id == nullptr)
    return EINVAL;
  *clock_id = attr->__clock;
  return 0;
}

/* ------------------------------------------------------------------ */
/* Read/write locks                                                    */
/*                                                                     */
/* FIFO waiter queue: readers at the head are granted as a batch, a  */
/* writer at the head is granted alone once readers drain.  A new    */
/* reader queues behind a waiting writer (writer preference through  */
/* queue order), so writers cannot starve under reader load.         */
/* ------------------------------------------------------------------ */

static int rwlock_materialize(::pthread_rwlock_t *rwlock) {
  int claim = claim_state(&rwlock->__state, 0);
  if (claim < 0)
    return EINVAL;
  if (claim == 1) {
    InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
    rwlock->__head = nullptr;
    rwlock->__tail = nullptr;
    rwlock->__readers = 0;
    rwlock->__writers_waiting = 0;
    rwlock->__writer_active = 0;
    rwlock->__writer_owner = nullptr;
    publish_state(&rwlock->__state, 2);
  }
  return 0;
}

int pthread_rwlock_init(::pthread_rwlock_t *rwlock,
                        const ::pthread_rwlockattr_t *attr) {
  if (rwlock == nullptr)
    return EINVAL;
  if (attr != nullptr && attr->__pshared == PTHREAD_PROCESS_SHARED)
    return ENOTSUP;
  int claim = claim_state(&rwlock->__state, 1);
  if (claim == 0) {
    EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
    int busy = rwlock->__readers != 0 || rwlock->__writer_active ||
               rwlock->__head != nullptr;
    LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
    if (busy)
      return EBUSY;
    DeleteCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
    publish_state(&rwlock->__state, 3);
    claim = claim_state(&rwlock->__state, 1);
    if (claim != 1)
      return EINVAL;
  }
  InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
  rwlock->__head = nullptr;
  rwlock->__tail = nullptr;
  rwlock->__readers = 0;
  rwlock->__writers_waiting = 0;
  rwlock->__writer_active = 0;
  rwlock->__writer_owner = nullptr;
  publish_state(&rwlock->__state, 2);
  return 0;
}

int pthread_rwlock_destroy(::pthread_rwlock_t *rwlock) {
  if (rwlock == nullptr)
    return EINVAL;
  unsigned int s = rwlock->__state;
  if (s == 0) {
    publish_state(&rwlock->__state, 3);
    return 0;
  }
  if (s != 2)
    return EINVAL;
  EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
  int busy = rwlock->__readers != 0 || rwlock->__writer_active ||
             rwlock->__head != nullptr;
  LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
  if (busy)
    return EBUSY;
  DeleteCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
  publish_state(&rwlock->__state, 3);
  return 0;
}

/* Grant from the head of the queue while the lock state allows.
 * Internal critical section must be held.  Granted waiters have
 * their reader count / writer ownership recorded here, before they
 * wake, so a timeout racing the grant resolves as "granted". */
static void rwlock_grant(::pthread_rwlock_t *rwlock) {
  while (rwlock->__head != nullptr) {
    Waiter *w = static_cast<Waiter *>(rwlock->__head);
    if (w->is_writer) {
      if (rwlock->__writer_active || rwlock->__readers != 0)
        break;
      waiter_dequeue_head(reinterpret_cast<Waiter **>(&rwlock->__head),
                           reinterpret_cast<Waiter **>(&rwlock->__tail));
      rwlock->__writers_waiting--;
      rwlock->__writer_active = 1;
      rwlock->__writer_owner = w->thread;
      waiter_grant(w);
      break; /* writer is exclusive */
    }
    if (rwlock->__writer_active)
      break;
    waiter_dequeue_head(reinterpret_cast<Waiter **>(&rwlock->__head),
                           reinterpret_cast<Waiter **>(&rwlock->__tail));
    rwlock->__readers++;
    waiter_grant(w);
    /* keep granting consecutive readers */
  }
}

static int rwlock_lock_common(::pthread_rwlock_t *rwlock, int is_writer,
                              ::clockid_t clock_id,
                              const ::timespec *abstime, int try_only) {
  if (rwlock == nullptr)
    return EINVAL;
  int rc = rwlock_materialize(rwlock);
  if (rc != 0)
    return rc;
  if (abstime != nullptr && ms_until(clock_id, abstime) < 0)
    return EINVAL;

  EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
  if (!is_writer && !rwlock->__writer_active &&
      (try_only || rwlock->__writers_waiting == 0)) {
    rwlock->__readers++;
    LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
    return 0;
  }
  if (is_writer && !rwlock->__writer_active && rwlock->__readers == 0 &&
      rwlock->__head == nullptr) {
    rwlock->__writer_active = 1;
    rwlock->__writer_owner = self_descriptor();
    LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
    return 0;
  }
  if (try_only) {
    LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
    return EBUSY;
  }

  Waiter waiter;
  rc = waiter_init(&waiter, is_writer);
  if (rc != 0) {
    LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
    return rc;
  }
  waiter_enqueue(reinterpret_cast<Waiter **>(&rwlock->__head),
                 reinterpret_cast<Waiter **>(&rwlock->__tail), &waiter);
  if (is_writer)
    rwlock->__writers_waiting++;
  LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));

  int wait_rc = wait_event_until(waiter.event, clock_id, abstime);

  EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
  if (waiter.granted) {
    wait_rc = 0; /* ownership already recorded by the granter */
  } else {
    waiter_remove(reinterpret_cast<Waiter **>(&rwlock->__head),
                    reinterpret_cast<Waiter **>(&rwlock->__tail), &waiter);
    if (is_writer)
      rwlock->__writers_waiting--;
    if (wait_rc == 0)
      wait_rc = ETIMEDOUT;
    /* Removing a head writer may unblock queued readers. */
    rwlock_grant(rwlock);
  }
  LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
  CloseHandle(waiter.event);
  if (wait_rc == WAIT_CANCELED)
    pthread_testcancel();
  return wait_rc;
}

int pthread_rwlock_rdlock(::pthread_rwlock_t *rwlock) {
  return rwlock_lock_common(rwlock, 0, CLOCK_REALTIME, nullptr, 0);
}
int pthread_rwlock_tryrdlock(::pthread_rwlock_t *rwlock) {
  return rwlock_lock_common(rwlock, 0, CLOCK_REALTIME, nullptr, 1);
}
int pthread_rwlock_timedrdlock(::pthread_rwlock_t *rwlock,
                               const ::timespec *abstime) {
  if (abstime == nullptr)
    return EINVAL;
  return rwlock_lock_common(rwlock, 0, CLOCK_REALTIME, abstime, 0);
}
int pthread_rwlock_clockrdlock(::pthread_rwlock_t *rwlock, ::clockid_t clock_id,
                               const ::timespec *abstime) {
  if (abstime == nullptr)
    return EINVAL;
  return rwlock_lock_common(rwlock, 0, clock_id, abstime, 0);
}
int pthread_rwlock_wrlock(::pthread_rwlock_t *rwlock) {
  return rwlock_lock_common(rwlock, 1, CLOCK_REALTIME, nullptr, 0);
}
int pthread_rwlock_trywrlock(::pthread_rwlock_t *rwlock) {
  return rwlock_lock_common(rwlock, 1, CLOCK_REALTIME, nullptr, 1);
}
int pthread_rwlock_timedwrlock(::pthread_rwlock_t *rwlock,
                               const ::timespec *abstime) {
  if (abstime == nullptr)
    return EINVAL;
  return rwlock_lock_common(rwlock, 1, CLOCK_REALTIME, abstime, 0);
}
int pthread_rwlock_clockwrlock(::pthread_rwlock_t *rwlock, ::clockid_t clock_id,
                               const ::timespec *abstime) {
  if (abstime == nullptr)
    return EINVAL;
  return rwlock_lock_common(rwlock, 1, clock_id, abstime, 0);
}

int pthread_rwlock_unlock(::pthread_rwlock_t *rwlock) {
  if (rwlock == nullptr)
    return EINVAL;
  int rc = rwlock_materialize(rwlock);
  if (rc != 0)
    return rc;
  EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
  if (rwlock->__writer_active) {
    if (rwlock->__writer_owner != self_descriptor()) {
      LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
      return EPERM;
    }
    rwlock->__writer_active = 0;
    rwlock->__writer_owner = nullptr;
    rwlock_grant(rwlock);
  } else if (rwlock->__readers != 0) {
    /* Reader ownership is not tracked per thread (POSIX requires
     * the unlocking thread to hold the read lock; violating that is
     * undefined). */
    rwlock->__readers--;
    if (rwlock->__readers == 0)
      rwlock_grant(rwlock);
  } else {
    LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
    return EPERM;
  }
  LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION *>(&rwlock->__cs));
  return 0;
}

int pthread_rwlockattr_init(::pthread_rwlockattr_t *attr) {
  if (attr == nullptr)
    return EINVAL;
  attr->__pshared = PTHREAD_PROCESS_PRIVATE;
  return 0;
}
int pthread_rwlockattr_destroy(::pthread_rwlockattr_t *attr) {
  return attr == nullptr ? EINVAL : 0;
}
int pthread_rwlockattr_setpshared(::pthread_rwlockattr_t *attr, int pshared) {
  if (attr == nullptr || (pshared != PTHREAD_PROCESS_PRIVATE &&
                       pshared != PTHREAD_PROCESS_SHARED))
    return EINVAL;
  attr->__pshared = pshared;
  return 0;
}
int pthread_rwlockattr_getpshared(const ::pthread_rwlockattr_t *attr,
                                  int *pshared) {
  if (attr == nullptr || pshared == nullptr)
    return EINVAL;
  *pshared = attr->__pshared;
  return 0;
}

/* ------------------------------------------------------------------ */
/* Once                                                                */
/* ------------------------------------------------------------------ */

/* States: 0 = not run, 1 = running, 2 = done.  Waiters spin with
 * Sleep: once-initialisation contention is rare and short, and
 * there is no INIT_ONCE to delegate to.  If the init routine exits
 * the thread or throws through pthread_once, the control stays in
 * state 1 forever (POSIX leaves this undefined; libc++'s call_once
 * does not rely on it). */
int pthread_once(::pthread_once_t *once_control, void (*init_routine)(void)) {
  if (once_control == nullptr || init_routine == nullptr)
    return EINVAL;
  for (;;) {
    unsigned int s = *once_control;
    if (s == 2)
      return 0;
    if (s == 0) {
      if (InterlockedCompareExchange(reinterpret_cast<volatile int32_t *>(once_control), 1,
                                     0) == 0) {
        init_routine();
        InterlockedExchange(reinterpret_cast<volatile int32_t *>(once_control), 2);
        return 0;
      }
      continue;
    }
    Sleep(1);
  }
}

/* ------------------------------------------------------------------ */
/* Keys                                                                */
/* ------------------------------------------------------------------ */

static struct {
  int used;
  void (*destructor)(void *);
  unsigned int generation;
} key_table[PTHREAD_KEYS_MAX];

int pthread_key_create(::pthread_key_t *key, void (*destructor)(void *)) {
  if (key == nullptr)
    return EINVAL;
  lock_registry();
  for (unsigned int i = 0; i < PTHREAD_KEYS_MAX; i++) {
    if (!key_table[i].used) {
      key_table[i].used = 1;
      key_table[i].destructor = destructor;
      key_table[i].generation++;
      *key = i;
      unlock_registry();
      return 0;
    }
  }
  unlock_registry();
  return EAGAIN;
}

int pthread_key_delete(::pthread_key_t key) {
  if (key >= PTHREAD_KEYS_MAX)
    return EINVAL;
  lock_registry();
  if (!key_table[key].used) {
    unlock_registry();
    return EINVAL;
  }
  key_table[key].used = 0;
  key_table[key].destructor = nullptr;
  key_table[key].generation++; /* stale per-thread values die here */
  unlock_registry();
  return 0;
}

void *pthread_getspecific(::pthread_key_t key) {
  if (key >= PTHREAD_KEYS_MAX)
    return nullptr;
  Descriptor *self = self_descriptor();
  lock_registry();
  void *value = nullptr;
  if (key_table[key].used &&
      self->key_gens[key] == key_table[key].generation)
    value = self->key_values[key];
  unlock_registry();
  return value;
}

int pthread_setspecific(::pthread_key_t key, const void *value) {
  if (key >= PTHREAD_KEYS_MAX)
    return EINVAL;
  Descriptor *self = self_descriptor();
  lock_registry();
  if (!key_table[key].used) {
    unlock_registry();
    return EINVAL;
  }
  self->key_values[key] = const_cast<void *>(value);
  self->key_gens[key] = key_table[key].generation;
  unlock_registry();
  return 0;
}

/* Run key destructors for the exiting thread, up to
 * PTHREAD_DESTRUCTOR_ITERATIONS rounds (a destructor may set a new
 * value for its own or another key).  Runs before emutls
 * unregistration: libc++abi's __cxa_thread_atexit list hangs off a
 * pthread key, and those C++ thread_local destructors may access
 * thread_local storage. */
static void run_key_destructors(Descriptor *self) {
  for (int round = 0; round < PTHREAD_DESTRUCTOR_ITERATIONS; round++) {
    int any = 0;
    for (unsigned int i = 0; i < PTHREAD_KEYS_MAX; i++) {
      void (*destructor)(void *) = nullptr;
      void *value = nullptr;
      lock_registry();
      if (key_table[i].used &&
          self->key_gens[i] == key_table[i].generation &&
          self->key_values[i] != nullptr && key_table[i].destructor != nullptr) {
        destructor = key_table[i].destructor;
        value = self->key_values[i];
        self->key_values[i] = nullptr;
      }
      unlock_registry();
      if (destructor != nullptr) {
        any = 1;
        destructor(value);
      }
    }
    if (!any)
      break;
  }
}

/* ------------------------------------------------------------------ */
/* Thread attributes                                                   */
/* ------------------------------------------------------------------ */

#define WINCE_PTHREAD_DEFAULT_STACK (256u * 1024u)

int pthread_attr_init(::pthread_attr_t *attr) {
  if (attr == nullptr)
    return EINVAL;
  __builtin_memset(attr, 0, sizeof(*attr));
  attr->__detachstate = PTHREAD_CREATE_JOINABLE;
  attr->__inheritsched = PTHREAD_INHERIT_SCHED;
  attr->__schedpolicy = SCHED_OTHER;
  attr->__stacksize = WINCE_PTHREAD_DEFAULT_STACK;
  return 0;
}
int pthread_attr_destroy(::pthread_attr_t *attr) {
  return attr == nullptr ? EINVAL : 0;
}
int pthread_attr_setdetachstate(::pthread_attr_t *attr, int detachstate) {
  if (attr == nullptr || (detachstate != PTHREAD_CREATE_JOINABLE &&
                       detachstate != PTHREAD_CREATE_DETACHED))
    return EINVAL;
  attr->__detachstate = detachstate;
  return 0;
}
int pthread_attr_getdetachstate(const ::pthread_attr_t *attr, int *detachstate) {
  if (attr == nullptr || detachstate == nullptr)
    return EINVAL;
  *detachstate = attr->__detachstate;
  return 0;
}
int pthread_attr_setstacksize(::pthread_attr_t *attr, size_t stacksize) {
  if (attr == nullptr || stacksize < PTHREAD_STACK_MIN)
    return EINVAL;
  attr->__stacksize = stacksize;
  return 0;
}
int pthread_attr_getstacksize(const ::pthread_attr_t *attr, size_t *stacksize) {
  if (attr == nullptr || stacksize == nullptr)
    return EINVAL;
  *stacksize = attr->__stacksize;
  return 0;
}
int pthread_attr_setguardsize(::pthread_attr_t *attr, size_t guardsize) {
  if (attr == nullptr)
    return EINVAL;
  attr->__guardsize = guardsize; /* stored; OS guard is not tunable here */
  return 0;
}
int pthread_attr_getguardsize(const ::pthread_attr_t *attr, size_t *guardsize) {
  if (attr == nullptr || guardsize == nullptr)
    return EINVAL;
  *guardsize = attr->__guardsize;
  return 0;
}
int pthread_attr_setinheritsched(::pthread_attr_t *attr, int inheritsched) {
  if (attr == nullptr || (inheritsched != PTHREAD_INHERIT_SCHED &&
                       inheritsched != PTHREAD_EXPLICIT_SCHED))
    return EINVAL;
  attr->__inheritsched = inheritsched;
  return 0;
}
int pthread_attr_getinheritsched(const ::pthread_attr_t *attr,
                                 int *inheritsched) {
  if (attr == nullptr || inheritsched == nullptr)
    return EINVAL;
  *inheritsched = attr->__inheritsched;
  return 0;
}
int pthread_attr_setschedpolicy(::pthread_attr_t *attr, int policy) {
  if (attr == nullptr ||
      (policy != SCHED_OTHER && policy != SCHED_FIFO && policy != SCHED_RR))
    return EINVAL;
  attr->__schedpolicy = policy; /* stored, not applied (see pthread.h) */
  return 0;
}
int pthread_attr_getschedpolicy(const ::pthread_attr_t *attr, int *policy) {
  if (attr == nullptr || policy == nullptr)
    return EINVAL;
  *policy = attr->__schedpolicy;
  return 0;
}
int pthread_attr_setschedparam(::pthread_attr_t *attr,
                               const ::sched_param *param) {
  if (attr == nullptr || param == nullptr)
    return EINVAL;
  attr->__schedparam = *param;
  return 0;
}
int pthread_attr_getschedparam(const ::pthread_attr_t *attr,
                               ::sched_param *param) {
  if (attr == nullptr || param == nullptr)
    return EINVAL;
  *param = attr->__schedparam;
  return 0;
}
int pthread_attr_setscope(::pthread_attr_t *attr, int scope) {
  if (attr == nullptr)
    return EINVAL;
  if (scope == PTHREAD_SCOPE_PROCESS)
    return ENOTSUP;
  if (scope != PTHREAD_SCOPE_SYSTEM)
    return EINVAL;
  return 0;
}
int pthread_attr_getscope(const ::pthread_attr_t *attr, int *scope) {
  if (attr == nullptr || scope == nullptr)
    return EINVAL;
  *scope = PTHREAD_SCOPE_SYSTEM;
  return 0;
}

/* ------------------------------------------------------------------ */
/* Cleanup handlers                                                    */
/* ------------------------------------------------------------------ */

void __pthread_cleanup_push(::__pthread_cleanup_buffer *buffer,
                            void (*routine)(void *), void *arg) {
  Descriptor *self = self_descriptor();
  buffer->__routine = routine;
  buffer->__arg = arg;
  buffer->__prev = self->cleanup_top;
  self->cleanup_top = buffer;
}

void __pthread_cleanup_pop(::__pthread_cleanup_buffer *buffer,
                           int execute) {
  Descriptor *self = self_descriptor();
  if (self->cleanup_top == buffer)
    self->cleanup_top = buffer->__prev;
  if (execute)
    buffer->__routine(buffer->__arg);
}

static void run_cleanup_handlers(Descriptor *self) {
  while (self->cleanup_top != nullptr) {
    ::__pthread_cleanup_buffer *buffer = self->cleanup_top;
    self->cleanup_top = buffer->__prev;
    buffer->__routine(buffer->__arg);
  }
}

/* ------------------------------------------------------------------ */
/* Create / exit / join / detach                                       */
/* ------------------------------------------------------------------ */

/* Drop one descriptor reference; the last dropper closes handles and
 * frees.  The thread itself and the creator (join/detach side) each
 * hold one reference, so neither can free the descriptor under the
 * other.  Must not be called for the main/foreign descriptors. */
static void descriptor_release(Descriptor *t) {
  if (InterlockedDecrement(&t->refcount) != 0)
    return;
  lock_registry();
  Descriptor **link = &thread_list;
  while (*link != nullptr && *link != t)
    link = &(*link)->next;
  if (*link == t)
    *link = t->next;
  unlock_registry();
  if (t->done_event != nullptr)
    CloseHandle(t->done_event);
  if (t->handle != nullptr)
    CloseHandle(t->handle);
  heap_free(t);
}

static int descriptor_is_live(::pthread_t thread) {
  if (thread == nullptr)
    return 0;
  if (thread == &main_thread || thread == &foreign_thread)
    return 1;
  lock_registry();
  int live = 0;
  for (Descriptor *t = thread_list; t != nullptr; t = t->next)
    if (t == thread)
      live = 1;
  unlock_registry();
  return live;
}

/* Common thread-exit sequence.  Order matters:
 *   1. cleanup handlers, then key destructors (C++ thread_local
 *      destructors ride a pthread key and may touch thread_local),
 *   2. publish result, then unregister from emutls -- after this,
 *      no thread_local/errno access may happen on this thread,
 *   3. set done_event for a joiner,
 *   4. drop the thread's descriptor reference (may free it),
 *   5. ExitThread.
 * Unregistration must precede done_event: a joiner that returns and
 * immediately creates new threads can be handed this thread's stack
 * address range by the OS, and if the range is still registered the
 * new thread's registration fails on overlap and it runs in the
 * shared default emutls context (see register_current_stack).
 * Step 4 can call free(), which sets errno only on failure; that
 * lands in the default emutls context, as it already could when the
 * joiner dropped the last reference. */
[[noreturn]] static void thread_finish(
    Descriptor *self, void *result) {
  run_cleanup_handlers(self);
  run_key_destructors(self);

  self->result = result;
  InterlockedExchange(reinterpret_cast<volatile int32_t *>(&self->finished), 1);

  void *emutls_handle = self->emutls_handle;
  self->emutls_handle = nullptr;
  self->stack_low = 0;
  self->stack_high = 0;
  if (emutls_handle != nullptr)
    __wince_emutls_unregister_thread(emutls_handle);

  if (self->done_event != nullptr)
    EventModify(self->done_event, EVENT_SET);
  descriptor_release(self);
  ExitThread(0);
  __builtin_unreachable();
}

/* CreateThread enters the start routine with SP only 4-byte aligned
 * on this device (measured: worker frame address & 7 == 4, libc-l4
 * artifact44), violating the AAPCS 8-byte stack alignment that
 * compiled code assumes at public interfaces.  Most code survives,
 * but snprintf/printf_core uses 8-byte accesses and the worker
 * faulted inside snprintf, wedging pthread_join.  Realign SP in a
 * naked entry shim before any C code runs.  The C trampoline never
 * returns (thread_finish calls ExitThread); the restore path is
 * for completeness. */
static DWORD thread_trampoline(void *param) __asm__("__wince_thread_trampoline");
__attribute__((naked)) static DWORD thread_trampoline_entry(void *param) {
  __asm__ volatile(
      "push {r4, lr}\n"
      "mov r4, sp\n"
      "mov r1, sp\n"
      "lsrs r1, r1, #3\n"
      "lsls r1, r1, #3\n"
      "mov sp, r1\n"
      "bl __wince_thread_trampoline\n"
      "mov sp, r4\n"
      "pop {r4, pc}\n");
}
__attribute__((used)) static DWORD thread_trampoline(void *param) {
  Descriptor *self = static_cast<Descriptor *>(param);
  /* Register the stack range before any user code (or errno /
   * thread_local access) runs on this thread. */
  register_current_stack(self);
  /* Pre-allocate the errno emutls slot; see src/errno.c. */
  (void)*__errno_location();
  void *result = self->start(self->arg);
  thread_finish(self, result);
}

int pthread_create(::pthread_t *thread, const ::pthread_attr_t *attr,
                   void *(*start_routine)(void *), void *arg) {
  if (thread == nullptr || start_routine == nullptr)
    return EINVAL;
  Descriptor *t = static_cast<Descriptor *>(heap_alloc(sizeof(*t)));
  if (t != nullptr)
    __builtin_memset(t, 0, sizeof(*t));
  if (t == nullptr)
    return EAGAIN;
  t->start = start_routine;
  t->arg = arg;
  t->refcount = 2; /* creator + thread */
  t->detached =
      attr != nullptr && attr->__detachstate == PTHREAD_CREATE_DETACHED;
  t->stack_size =
      attr != nullptr && attr->__stacksize != 0 ? attr->__stacksize
                                             : WINCE_PTHREAD_DEFAULT_STACK;
  t->done_event = CreateEventW(nullptr, 1, 0, nullptr);
  if (t->done_event == nullptr) {
    heap_free(t);
    return EAGAIN;
  }

  lock_registry();
  t->next = thread_list;
  thread_list = t;
  unlock_registry();

  /* An explicit stack size is always passed: the emutls fallback
   * estimate needs it, and the OS default is unmeasured.  Whether
   * WinCE treats this as reserve or commit size is a QEMU
   * measurement point (design/pthread.md). */
  t->handle = CreateThread(nullptr, t->stack_size, thread_trampoline_entry, t, 0,
                           &t->tid);
  if (t->handle == nullptr) {
    lock_registry();
    Descriptor **link = &thread_list;
    while (*link != nullptr && *link != t)
      link = &(*link)->next;
    if (*link == t)
      *link = t->next;
    unlock_registry();
    CloseHandle(t->done_event);
    heap_free(t);
    return EAGAIN;
  }
  *thread = t;
  if (t->detached)
    descriptor_release(t); /* creator reference dropped immediately */
  return 0;
}

int pthread_join(::pthread_t thread, void **retval) {
  if (!descriptor_is_live(thread))
    return ESRCH;
  if (thread == self_descriptor())
    return EDEADLK;
  if (thread == &main_thread || thread == &foreign_thread)
    return EINVAL;
  lock_registry();
  int detached = thread->detached;
  unlock_registry();
  if (detached)
    return EINVAL;
  for (;;) {
    DWORD rc = WaitForSingleObject(thread->done_event, 10);
    if (rc == WAIT_OBJECT_0)
      break;
    if (rc != WAIT_TIMEOUT)
      return EINVAL;
    pthread_testcancel(); // join is a cancellation point
  }
  if (retval != nullptr)
    *retval = thread->result;
  descriptor_release(thread);
  return 0;
}

int pthread_detach(::pthread_t thread) {
  if (!descriptor_is_live(thread))
    return ESRCH;
  if (thread == &main_thread || thread == &foreign_thread)
    return EINVAL;
  lock_registry();
  if (thread->detached) {
    unlock_registry();
    return EINVAL;
  }
  thread->detached = 1;
  unlock_registry();
  descriptor_release(thread);
  return 0;
}

[[noreturn]] void pthread_exit(void *retval) {
  Descriptor *self = self_descriptor();
  if (self == &main_thread || self == &foreign_thread) {
    /* POSIX: other threads keep running; the process exits when the
     * last thread finishes.  We cannot observe that reliably for
     * foreign threads, so the main thread parks after running its
     * destructors (documented in pthread.h).  exit() is the way to
     * terminate the process. */
    run_cleanup_handlers(self);
    run_key_destructors(self);
    for (;;)
      Sleep(1000);
  }
  thread_finish(self, retval);
}


/* ------------------------------------------------------------------ */
/* Surface beyond libc-min: attr stack, robust/kind, spin, barrier,   */
/* atfork, names, ids.  Stored/not-applied where WinCE has no         */
/* corresponding mechanism, like the sched attributes above.         */
/* ------------------------------------------------------------------ */

int pthread_attr_setstack(::pthread_attr_t *attr, void *stackaddr,
                          size_t stacksize) {
  if (attr == nullptr || stackaddr == nullptr ||
      stacksize < PTHREAD_STACK_MIN)
    return EINVAL;
  // Stored only: CreateThread always allocates the stack on WinCE,
  // so a user-supplied stack cannot be honoured.  pthread_create
  // still uses stacksize as the requested size.
  attr->__stack = stackaddr;
  attr->__stacksize = stacksize;
  return 0;
}
int pthread_attr_getstack(const ::pthread_attr_t *__restrict attr,
                          void **__restrict stackaddr,
                          size_t *__restrict stacksize) {
  if (attr == nullptr || stackaddr == nullptr || stacksize == nullptr)
    return EINVAL;
  *stackaddr = attr->__stack;
  *stacksize = attr->__stacksize;
  return 0;
}

int pthread_mutexattr_setrobust(::pthread_mutexattr_t *attr, int robust) {
  if (attr == nullptr ||
      (robust != PTHREAD_MUTEX_STALLED && robust != PTHREAD_MUTEX_ROBUST))
    return EINVAL;
  if (robust == PTHREAD_MUTEX_ROBUST)
    return ENOTSUP; // no owner-death detection without thread ids
  attr->__robust = robust;
  return 0;
}
int pthread_mutexattr_getrobust(const ::pthread_mutexattr_t *attr,
                                int *robust) {
  if (attr == nullptr || robust == nullptr)
    return EINVAL;
  *robust = attr->__robust;
  return 0;
}

int pthread_rwlockattr_setkind_np(::pthread_rwlockattr_t *attr, int pref) {
  if (attr == nullptr || pref < PTHREAD_RWLOCK_PREFER_READER_NP ||
      pref > PTHREAD_RWLOCK_PREFER_WRITER_NONRECURSIVE_NP)
    return EINVAL;
  attr->__pref = pref; // stored; queue order already prefers writers
  return 0;
}
int pthread_rwlockattr_getkind_np(const ::pthread_rwlockattr_t *__restrict attr,
                                  int *__restrict pref) {
  if (attr == nullptr || pref == nullptr)
    return EINVAL;
  *pref = attr->__pref;
  return 0;
}

int pthread_spin_init(::pthread_spinlock_t *lock, int pshared) {
  if (lock == nullptr)
    return EINVAL;
  if (pshared == PTHREAD_PROCESS_SHARED)
    return ENOTSUP;
  if (pshared != PTHREAD_PROCESS_PRIVATE)
    return EINVAL;
  lock->__lock = 0;
  lock->__owner = nullptr;
  lock->__pshared = pshared;
  return 0;
}
int pthread_spin_destroy(::pthread_spinlock_t *lock) {
  if (lock == nullptr)
    return EINVAL;
  return lock->__lock != 0 ? EBUSY : 0;
}
int pthread_spin_trylock(::pthread_spinlock_t *lock) {
  if (lock == nullptr)
    return EINVAL;
  if (InterlockedCompareExchange(
          reinterpret_cast<volatile int32_t *>(&lock->__lock), 1, 0) != 0)
    return EBUSY;
  lock->__owner = self_descriptor();
  return 0;
}
int pthread_spin_lock(::pthread_spinlock_t *lock) {
  if (lock == nullptr)
    return EINVAL;
  // Spin briefly, then Sleep: a pure spin would starve the holder on
  // a single-core device.
  for (int spin = 0;; ++spin) {
    if (InterlockedCompareExchange(
            reinterpret_cast<volatile int32_t *>(&lock->__lock), 1, 0) == 0) {
      lock->__owner = self_descriptor();
      return 0;
    }
    if (spin >= 64) {
      cancel_check_async();
      Sleep(1);
    }
  }
}
int pthread_spin_unlock(::pthread_spinlock_t *lock) {
  if (lock == nullptr)
    return EINVAL;
  if (lock->__lock == 0 || lock->__owner != self_descriptor())
    return EPERM;
  lock->__owner = nullptr;
  InterlockedExchange(reinterpret_cast<volatile int32_t *>(&lock->__lock), 0);
  return 0;
}

int pthread_barrierattr_init(::pthread_barrierattr_t *attr) {
  if (attr == nullptr)
    return EINVAL;
  attr->__pshared = PTHREAD_PROCESS_PRIVATE;
  return 0;
}
int pthread_barrierattr_destroy(::pthread_barrierattr_t *attr) {
  return attr == nullptr ? EINVAL : 0;
}
int pthread_barrierattr_getpshared(const ::pthread_barrierattr_t *attr,
                                   int *pshared) {
  if (attr == nullptr || pshared == nullptr)
    return EINVAL;
  *pshared = attr->__pshared;
  return 0;
}
int pthread_barrierattr_setpshared(::pthread_barrierattr_t *attr,
                                   int pshared) {
  if (attr == nullptr || (pshared != PTHREAD_PROCESS_PRIVATE &&
                          pshared != PTHREAD_PROCESS_SHARED))
    return EINVAL;
  attr->__pshared = pshared;
  return 0;
}

int pthread_barrier_init(::pthread_barrier_t *__restrict barrier,
                         const ::pthread_barrierattr_t *__restrict attr,
                         unsigned count) {
  if (barrier == nullptr || count == 0)
    return EINVAL;
  if (attr != nullptr && attr->__pshared == PTHREAD_PROCESS_SHARED)
    return ENOTSUP;
  barrier->__expected = count;
  barrier->__waiting = 0;
  barrier->__phase = 0;
  barrier->__pshared = PTHREAD_PROCESS_PRIVATE;
  int rc = pthread_impl::pthread_mutex_init(&barrier->__mutex, nullptr);
  if (rc != 0)
    return rc;
  return pthread_impl::pthread_cond_init(&barrier->__cond, nullptr);
}
int pthread_barrier_wait(::pthread_barrier_t *barrier) {
  if (barrier == nullptr || barrier->__expected == 0)
    return EINVAL;
  int rc = pthread_impl::pthread_mutex_lock(&barrier->__mutex);
  if (rc != 0)
    return rc;
  unsigned int phase = barrier->__phase;
  if (++barrier->__waiting >= barrier->__expected) {
    barrier->__waiting = 0;
    barrier->__phase++;
    pthread_impl::pthread_cond_broadcast(&barrier->__cond);
    pthread_impl::pthread_mutex_unlock(&barrier->__mutex);
    return PTHREAD_BARRIER_SERIAL_THREAD;
  }
  while (barrier->__phase == phase)
    pthread_impl::pthread_cond_wait(&barrier->__cond, &barrier->__mutex);
  pthread_impl::pthread_mutex_unlock(&barrier->__mutex);
  return 0;
}
int pthread_barrier_destroy(::pthread_barrier_t *barrier) {
  if (barrier == nullptr)
    return EINVAL;
  int rc = pthread_impl::pthread_mutex_lock(&barrier->__mutex);
  if (rc != 0)
    return rc;
  int busy = barrier->__waiting != 0;
  pthread_impl::pthread_mutex_unlock(&barrier->__mutex);
  if (busy)
    return EBUSY;
  pthread_impl::pthread_cond_destroy(&barrier->__cond);
  pthread_impl::pthread_mutex_destroy(&barrier->__mutex);
  barrier->__expected = 0;
  return 0;
}

int pthread_atfork(::__atfork_callback_t, ::__atfork_callback_t,
                   ::__atfork_callback_t) {
  // There is no fork on WinCE (wait/waitpid report ECHILD, stage
  // L3); registering handlers is accepted and they never run, which
  // is what a fork-less process observes either way.
  return 0;
}

int pthread_getattr_np(::pthread_t thread, ::pthread_attr_t *attr) {
  if (thread == nullptr || attr == nullptr || !descriptor_is_live(thread))
    return EINVAL;
  int rc = pthread_impl::pthread_attr_init(attr);
  if (rc != 0)
    return rc;
  Descriptor *t = thread;
  if (t->stack_size != 0)
    attr->__stacksize = t->stack_size;
  if (t->stack_low != 0)
    attr->__stack = reinterpret_cast<void *>(t->stack_low);
  attr->__detachstate =
      t->detached ? PTHREAD_CREATE_DETACHED : PTHREAD_CREATE_JOINABLE;
  return 0;
}

int pthread_setname_np(::pthread_t thread, const char *name) {
  if (thread == nullptr || name == nullptr || !descriptor_is_live(thread))
    return EINVAL;
  Descriptor *t = thread;
  size_t i = 0;
  for (; i + 1 < sizeof(t->name) && name[i] != '\0'; ++i)
    t->name[i] = name[i];
  t->name[i] = '\0';
  return 0;
}
int pthread_getname_np(::pthread_t thread, char *name, size_t len) {
  if (thread == nullptr || name == nullptr || len == 0 ||
      !descriptor_is_live(thread))
    return EINVAL;
  Descriptor *t = thread;
  const char *src = t->name[0] != '\0' ? t->name
                    : t == &main_thread ? "main"
                                        : "";
  size_t i = 0;
  for (; i + 1 < len && src[i] != '\0'; ++i)
    name[i] = src[i];
  name[i] = '\0';
  return src[i] != '\0' ? ERANGE : 0;
}

::pthread_id_np_t pthread_getthreadid_np() {
  return reinterpret_cast<::pthread_id_np_t>(self_descriptor());
}
int pthread_getunique_np(const ::pthread_t *__restrict thread,
                         ::pthread_id_np_t *__restrict id) {
  if (thread == nullptr || id == nullptr)
    return EINVAL;
  *id = reinterpret_cast<::pthread_id_np_t>(*thread);
  return 0;
}

int pthread_cancel(::pthread_t thread) {
  if (thread == nullptr || !descriptor_is_live(thread))
    return ESRCH;
  Descriptor *t = thread;
  InterlockedExchange(&t->cancel_pending, 1);
  if (t == self_descriptor())
    pthread_testcancel();
  // Asynchronous target: every wait in this layer polls
  // cancel_check_async (10 ms), so a waiting thread exits
  // promptly; a busy-looping thread exits at its next
  // cancellation point (no safe thread-suspension primitive
  // is in the verified coredll import set).
  return 0;
}

void pthread_testcancel(void) {
  Descriptor *self = self_descriptor();
  pthread_deliver_pending();
  if (self->cancel_pending && self->cancel_state == 0) {
    InterlockedExchange(&self->cancel_pending, 0);
    pthread_exit(reinterpret_cast<void *>(static_cast<intptr_t>(-1)));
  }
}

int pthread_setcancelstate(int state, int *oldstate) {
  if (state != 0 && state != 1)
    return EINVAL;
  Descriptor *self = self_descriptor();
  if (oldstate != nullptr)
    *oldstate = self->cancel_state;
  self->cancel_state = state;
  if (state == 0 && self->cancel_type == 1)
    pthread_testcancel();
  return 0;
}

int pthread_setcanceltype(int type, int *oldtype) {
  if (type != 0 && type != 1)
    return EINVAL;
  Descriptor *self = self_descriptor();
  if (oldtype != nullptr)
    *oldtype = self->cancel_type;
  self->cancel_type = type;
  if (type == 1)
    pthread_testcancel();
  return 0;
}

int pthread_kill(::pthread_t thread, int sig) {
  if (sig < 0 || sig >= 32)
    return EINVAL;
  if (thread == nullptr || !descriptor_is_live(thread))
    return ESRCH;
  if (sig == 0)
    return 0;
  Descriptor *t = thread;
  if (t == self_descriptor())
    return raise(sig) == 0 ? 0 : EINVAL;
  // Queued; delivered when the target reaches a cancellation
  // point or pthread_deliver_pending (sleep/sem_wait in ext.cpp).
  InterlockedExchange(
      reinterpret_cast<volatile int32_t *>(&t->kill_pending),
      static_cast<int32_t>(t->kill_pending | (1u << (sig - 1))));
  return 0;
}

void pthread_deliver_pending(void) {
  Descriptor *self = self_descriptor();
  uint32_t pending = self->kill_pending;
  if (pending == 0)
    return;
  InterlockedExchange(
      reinterpret_cast<volatile int32_t *>(&self->kill_pending), 0);
  for (int sig = 1; sig < 32; ++sig)
    if (pending & (1u << (sig - 1)))
      raise(sig);
}


} // namespace pthread_impl
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

extern "C" void __wince_pthread_init_main(void) {
  LIBC_NAMESPACE::wince::pthread_impl::pthread_init_main();
}

// os::wince base contract (rust/os-wince-report.md 4.1):
// borrowed native thread handle for a pthread descriptor, or
// nullptr for the main thread, a foreign thread, or a descriptor
// that is no longer registered.  The descriptor owns the handle
// until join/detach reaps it; the caller must not close it.
// Classification: (2)似ているが違う -- pthread_t is a descriptor
// pointer here, the HANDLE behind it is the native identity.
// The registry walk validates the descriptor without
// dereferencing a stale pthread_t.
extern "C" void *__wince_pthread_to_handle(void *thread) {
  using namespace LIBC_NAMESPACE::wince::pthread_impl;
  if (thread == nullptr)
    return nullptr;
  lock_registry();
  for (Descriptor *t = thread_list; t != nullptr; t = t->next) {
    if (static_cast<void *>(t) == thread) {
      void *handle = t->handle;
      unlock_registry();
      return handle;
    }
  }
  unlock_registry();
  return nullptr;
}

// Ownership-transferring form of __wince_pthread_to_handle:
// the descriptor's handle is handed to the caller (who must
// CloseHandle it) and the descriptor forgets it, so join/detach
// reaping will not close it a second time.  The pthread itself
// is unaffected: join still waits on the descriptor's done
// event and still returns the result.  A second detach (or a
// detach of the main/foreign thread, or of a stale pthread_t)
// returns nullptr with nothing transferred.  Classification:
// (2) similar-but-different, like the borrowed form -- the
// descriptor is the owner being detached from.
extern "C" void *__wince_pthread_detach_handle(void *thread) {
  using namespace LIBC_NAMESPACE::wince::pthread_impl;
  if (thread == nullptr)
    return nullptr;
  lock_registry();
  for (Descriptor *t = thread_list; t != nullptr; t = t->next) {
    if (static_cast<void *>(t) == thread) {
      void *handle = t->handle;
      t->handle = nullptr;
      unlock_registry();
      return handle;
    }
  }
  unlock_registry();
  return nullptr;
}
