/* Host-only WinCE API shim for host_pthread_test.c (NOT built for
 * WinCE).  Implements the coredll entry points pthread.c uses on top
 * of host pthreads, so the pthread layer's logic (mutex/cond/rwlock
 * queues, once, keys, join/detach, stack-range registration) runs
 * with real host threads.  VirtualQuery reports the calling host
 * thread's real stack extent via pthread_getattr_np, which exercises
 * the exact-extent registration path; setting
 * host_shim_virtualquery_fails forces the stack-size estimate
 * fallback.  Device/QEMU behaviour is separate and still required.
 *
 * The pthread layer itself is compiled with its public symbols
 * renamed (wince_pthread_*) so they do not collide with the host
 * pthread symbols used here; see host_pthread_test.c for the exact
 * build command. */

#define _GNU_SOURCE
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../../crt/wince_api.h"

int host_shim_virtualquery_fails;

/* --- critical sections: recursive host mutex in the opaque slot --- */
_Static_assert(sizeof(pthread_mutex_t) <= 64, "CS storage too small");

void InitializeCriticalSection(WINCE_CRITICAL_SECTION *cs) {
  pthread_mutexattr_t attr;
  pthread_mutexattr_init(&attr);
  pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
  pthread_mutex_init((pthread_mutex_t *)cs, &attr);
  pthread_mutexattr_destroy(&attr);
}
void DeleteCriticalSection(WINCE_CRITICAL_SECTION *cs) {
  pthread_mutex_destroy((pthread_mutex_t *)cs);
}
void EnterCriticalSection(WINCE_CRITICAL_SECTION *cs) {
  pthread_mutex_lock((pthread_mutex_t *)cs);
}
void LeaveCriticalSection(WINCE_CRITICAL_SECTION *cs) {
  pthread_mutex_unlock((pthread_mutex_t *)cs);
}
BOOL TryEnterCriticalSection(WINCE_CRITICAL_SECTION *cs) {
  return pthread_mutex_trylock((pthread_mutex_t *)cs) == 0;
}

/* --- interlocked --- */
int32_t InterlockedExchange(volatile int32_t *target, int32_t value) {
  return __atomic_exchange_n((int32_t *)target, value, __ATOMIC_SEQ_CST);
}
int32_t InterlockedCompareExchange(volatile int32_t *target, int32_t exchange,
                                   int32_t comparand) {
  int32_t expected = comparand;
  __atomic_compare_exchange_n((int32_t *)target, &expected, exchange, 0,
                              __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
  return expected;
}
int32_t InterlockedIncrement(volatile int32_t *target) {
  return __atomic_add_fetch((int32_t *)target, 1, __ATOMIC_SEQ_CST);
}
int32_t InterlockedDecrement(volatile int32_t *target) {
  return __atomic_sub_fetch((int32_t *)target, 1, __ATOMIC_SEQ_CST);
}

void Sleep(DWORD milliseconds) {
  struct timespec ts = {(time_t)(milliseconds / 1000),
                        (long)(milliseconds % 1000) * 1000000L};
  nanosleep(&ts, NULL);
}

DWORD GetLastError(void) { return 0; }

/* --- events and thread handles --- */
#define SHIM_EVENT 1
#define SHIM_THREAD 2

struct shim_event {
  int type;
  pthread_mutex_t mutex;
  pthread_cond_t cond;
  int manual_reset;
  int signaled;
};

struct shim_thread {
  int type;
  pthread_t thread;
  DWORD (*start)(void *);
  void *param;
  pthread_mutex_t mutex;
  pthread_cond_t cond;
  int done;
};

HANDLE CreateEventW(void *security, BOOL manual_reset, BOOL initial_state,
                    const WCHAR *name) {
  (void)security;
  (void)name;
  struct shim_event *e = (struct shim_event *)calloc(1, sizeof(*e));
  if (e == NULL)
    return NULL;
  e->type = SHIM_EVENT;
  e->manual_reset = manual_reset;
  e->signaled = initial_state;
  pthread_mutex_init(&e->mutex, NULL);
  pthread_cond_init(&e->cond, NULL);
  return e;
}

BOOL EventModify(HANDLE handle, DWORD action) {
  struct shim_event *e = (struct shim_event *)handle;
  if (e == NULL || e->type != SHIM_EVENT)
    return 0;
  pthread_mutex_lock(&e->mutex);
  if (action == WINCE_EVENT_SET) {
    e->signaled = 1;
    pthread_cond_broadcast(&e->cond);
  } else if (action == WINCE_EVENT_RESET) {
    e->signaled = 0;
  } else if (action == WINCE_EVENT_PULSE) {
    pthread_cond_broadcast(&e->cond);
  }
  pthread_mutex_unlock(&e->mutex);
  return 1;
}

static void *shim_thread_main(void *param) {
  struct shim_thread *t = (struct shim_thread *)param;
  t->start(t->param);
  pthread_mutex_lock(&t->mutex);
  t->done = 1;
  pthread_cond_broadcast(&t->cond);
  pthread_mutex_unlock(&t->mutex);
  return NULL;
}

HANDLE CreateThread(void *security, size_t stack_size,
                    DWORD (*start)(void *), void *param, DWORD flags,
                    DWORD *thread_id) {
  (void)security;
  (void)flags;
  struct shim_thread *t = (struct shim_thread *)calloc(1, sizeof(*t));
  if (t == NULL)
    return NULL;
  t->type = SHIM_THREAD;
  t->start = start;
  t->param = param;
  pthread_mutex_init(&t->mutex, NULL);
  pthread_cond_init(&t->cond, NULL);
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  if (stack_size >= 16384)
    pthread_attr_setstacksize(&attr, stack_size);
  int rc = pthread_create(&t->thread, &attr, shim_thread_main, t);
  pthread_attr_destroy(&attr);
  if (rc != 0) {
    free(t);
    return NULL;
  }
  if (thread_id != NULL)
    *thread_id = (DWORD)(uintptr_t)t->thread;
  return t;
}

void ExitThread(DWORD exit_code) {
  (void)exit_code;
  pthread_exit(NULL);
}

DWORD WaitForSingleObject(HANDLE handle, DWORD timeout_ms) {
  if (handle == NULL)
    return 0xFFFFFFFFu;
  int type = *(int *)handle;
  pthread_mutex_t *mutex;
  pthread_cond_t *cond;
  int *flag;
  struct shim_event *e = NULL;
  if (type == SHIM_EVENT) {
    e = (struct shim_event *)handle;
    mutex = &e->mutex;
    cond = &e->cond;
    flag = &e->signaled;
  } else if (type == SHIM_THREAD) {
    struct shim_thread *t = (struct shim_thread *)handle;
    mutex = &t->mutex;
    cond = &t->cond;
    flag = &t->done;
  } else {
    return 0xFFFFFFFFu;
  }
  pthread_mutex_lock(mutex);
  int rc = 0;
  if (timeout_ms == WINCE_INFINITE) {
    while (!*flag)
      pthread_cond_wait(cond, mutex);
  } else {
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += (time_t)(timeout_ms / 1000);
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
      deadline.tv_sec += 1;
      deadline.tv_nsec -= 1000000000L;
    }
    while (!*flag && rc == 0)
      rc = pthread_cond_timedwait(cond, mutex, &deadline);
  }
  int signaled = *flag;
  if (signaled && e != NULL && !e->manual_reset)
    e->signaled = 0;
  pthread_mutex_unlock(mutex);
  return signaled ? 0u : 258u; /* WAIT_OBJECT_0 / WAIT_TIMEOUT */
}

BOOL CloseHandle(HANDLE handle) {
  if (handle == NULL)
    return 0;
  int type = *(int *)handle;
  if (type == SHIM_EVENT) {
    struct shim_event *e = (struct shim_event *)handle;
    pthread_mutex_destroy(&e->mutex);
    pthread_cond_destroy(&e->cond);
    free(e);
    return 1;
  }
  if (type == SHIM_THREAD) {
    struct shim_thread *t = (struct shim_thread *)handle;
    pthread_detach(t->thread);
    pthread_mutex_destroy(&t->mutex);
    pthread_cond_destroy(&t->cond);
    free(t);
    return 1;
  }
  return 0;
}

/* --- VirtualQuery: the calling thread's real stack extent --- */
size_t VirtualQuery(const void *addr, WINCE_MEMORY_BASIC_INFORMATION *info,
                    size_t info_size) {
  if (host_shim_virtualquery_fails || info_size < sizeof(*info))
    return 0;
  pthread_attr_t attr;
  if (pthread_getattr_np(pthread_self(), &attr) != 0)
    return 0;
  void *stack_addr = NULL;
  size_t stack_size = 0;
  pthread_attr_getstack(&attr, &stack_addr, &stack_size);
  pthread_attr_destroy(&attr);
  uintptr_t low = (uintptr_t)stack_addr;
  uintptr_t high = low + stack_size;
  uintptr_t a = (uintptr_t)addr;
  if (a < low || a >= high)
    return 0;
  memset(info, 0, sizeof(*info));
  info->base_address = stack_addr;
  info->allocation_base = stack_addr;
  info->region_size = stack_size;
  return sizeof(*info);
}

/* --- emutls registration stubs: record ranges, reject overlaps --- */
struct shim_emutls_range {
  uintptr_t low, high;
  struct shim_emutls_range *next;
};
static struct shim_emutls_range *emutls_ranges;
static pthread_mutex_t emutls_lock = PTHREAD_MUTEX_INITIALIZER;
int host_shim_emutls_registrations;
int host_shim_emutls_rejections;

void *__wince_emutls_register_thread(void *stack_low, void *stack_high) {
  uintptr_t low = (uintptr_t)stack_low;
  uintptr_t high = (uintptr_t)stack_high;
  if (low == 0 || low >= high)
    return NULL;
  pthread_mutex_lock(&emutls_lock);
  for (struct shim_emutls_range *r = emutls_ranges; r != NULL; r = r->next) {
    if (low < r->high && r->low < high) {
      host_shim_emutls_rejections++;
      pthread_mutex_unlock(&emutls_lock);
      return NULL;
    }
  }
  struct shim_emutls_range *r =
      (struct shim_emutls_range *)malloc(sizeof(*r));
  r->low = low;
  r->high = high;
  r->next = emutls_ranges;
  emutls_ranges = r;
  host_shim_emutls_registrations++;
  pthread_mutex_unlock(&emutls_lock);
  return r;
}

void __wince_emutls_unregister_thread(void *handle) {
  if (handle == NULL)
    return;
  pthread_mutex_lock(&emutls_lock);
  struct shim_emutls_range **link = &emutls_ranges;
  while (*link != NULL && *link != (struct shim_emutls_range *)handle)
    link = &(*link)->next;
  if (*link != NULL)
    *link = (*link)->next;
  pthread_mutex_unlock(&emutls_lock);
  free(handle);
}

/* pthread.c's clock_gettime reference is renamed to this so it does
 * not interpose the host clock_gettime used above. */
int wince_clock_gettime(int clk, struct timespec *ts) {
  return clock_gettime((clockid_t)clk, ts);
}
