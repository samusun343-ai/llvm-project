/* Host-only functional test for the Phase 2b pthread layer (NOT
 * built for WinCE).  pthread.c + errno.c are compiled for the host
 * with their public symbols renamed to wince_* so they coexist with
 * the host pthread implementation that host_wince_shim.c uses to
 * provide the WinCE primitives (CreateThread, events, critical
 * sections, VirtualQuery).  This exercises the layer's logic with
 * real threads; it does not prove device behaviour (CreateThread
 * stack semantics, VirtualQuery layout, EventModify) -- that is the
 * pthread_run QEMU sample's job.
 *
 * Build and run from wince-sysroot/:
 *   RENAMES="-Dpthread_create=wince_pthread_create
 *     -Dpthread_join=wince_pthread_join -Dpthread_detach=wince_pthread_detach
 *     -Dpthread_exit=wince_pthread_exit -Dpthread_self=wince_pthread_self
 *     -Dpthread_equal=wince_pthread_equal
 *     -Dpthread_getcpuclockid=wince_pthread_getcpuclockid
 *     -Dpthread_attr_init=wince_pthread_attr_init
 *     -Dpthread_attr_destroy=wince_pthread_attr_destroy
 *     -Dpthread_attr_setdetachstate=wince_pthread_attr_setdetachstate
 *     -Dpthread_attr_getdetachstate=wince_pthread_attr_getdetachstate
 *     -Dpthread_attr_setstacksize=wince_pthread_attr_setstacksize
 *     -Dpthread_attr_getstacksize=wince_pthread_attr_getstacksize
 *     -Dpthread_attr_setguardsize=wince_pthread_attr_setguardsize
 *     -Dpthread_attr_getguardsize=wince_pthread_attr_getguardsize
 *     -Dpthread_attr_setinheritsched=wince_pthread_attr_setinheritsched
 *     -Dpthread_attr_getinheritsched=wince_pthread_attr_getinheritsched
 *     -Dpthread_attr_setschedpolicy=wince_pthread_attr_setschedpolicy
 *     -Dpthread_attr_getschedpolicy=wince_pthread_attr_getschedpolicy
 *     -Dpthread_attr_setschedparam=wince_pthread_attr_setschedparam
 *     -Dpthread_attr_getschedparam=wince_pthread_attr_getschedparam
 *     -Dpthread_attr_setscope=wince_pthread_attr_setscope
 *     -Dpthread_attr_getscope=wince_pthread_attr_getscope
 *     -Dpthread_mutex_init=wince_pthread_mutex_init
 *     -Dpthread_mutex_destroy=wince_pthread_mutex_destroy
 *     -Dpthread_mutex_lock=wince_pthread_mutex_lock
 *     -Dpthread_mutex_trylock=wince_pthread_mutex_trylock
 *     -Dpthread_mutex_timedlock=wince_pthread_mutex_timedlock
 *     -Dpthread_mutex_clocklock=wince_pthread_mutex_clocklock
 *     -Dpthread_mutex_unlock=wince_pthread_mutex_unlock
 *     -Dpthread_mutexattr_init=wince_pthread_mutexattr_init
 *     -Dpthread_mutexattr_destroy=wince_pthread_mutexattr_destroy
 *     -Dpthread_mutexattr_settype=wince_pthread_mutexattr_settype
 *     -Dpthread_mutexattr_gettype=wince_pthread_mutexattr_gettype
 *     -Dpthread_mutexattr_setpshared=wince_pthread_mutexattr_setpshared
 *     -Dpthread_mutexattr_getpshared=wince_pthread_mutexattr_getpshared
 *     -Dpthread_cond_init=wince_pthread_cond_init
 *     -Dpthread_cond_destroy=wince_pthread_cond_destroy
 *     -Dpthread_cond_wait=wince_pthread_cond_wait
 *     -Dpthread_cond_timedwait=wince_pthread_cond_timedwait
 *     -Dpthread_cond_clockwait=wince_pthread_cond_clockwait
 *     -Dpthread_cond_signal=wince_pthread_cond_signal
 *     -Dpthread_cond_broadcast=wince_pthread_cond_broadcast
 *     -Dpthread_condattr_init=wince_pthread_condattr_init
 *     -Dpthread_condattr_destroy=wince_pthread_condattr_destroy
 *     -Dpthread_condattr_setpshared=wince_pthread_condattr_setpshared
 *     -Dpthread_condattr_getpshared=wince_pthread_condattr_getpshared
 *     -Dpthread_condattr_setclock=wince_pthread_condattr_setclock
 *     -Dpthread_condattr_getclock=wince_pthread_condattr_getclock
 *     -Dpthread_rwlock_init=wince_pthread_rwlock_init
 *     -Dpthread_rwlock_destroy=wince_pthread_rwlock_destroy
 *     -Dpthread_rwlock_rdlock=wince_pthread_rwlock_rdlock
 *     -Dpthread_rwlock_tryrdlock=wince_pthread_rwlock_tryrdlock
 *     -Dpthread_rwlock_timedrdlock=wince_pthread_rwlock_timedrdlock
 *     -Dpthread_rwlock_clockrdlock=wince_pthread_rwlock_clockrdlock
 *     -Dpthread_rwlock_wrlock=wince_pthread_rwlock_wrlock
 *     -Dpthread_rwlock_trywrlock=wince_pthread_rwlock_trywrlock
 *     -Dpthread_rwlock_timedwrlock=wince_pthread_rwlock_timedwrlock
 *     -Dpthread_rwlock_clockwrlock=wince_pthread_rwlock_clockwrlock
 *     -Dpthread_rwlock_unlock=wince_pthread_rwlock_unlock
 *     -Dpthread_rwlockattr_init=wince_pthread_rwlockattr_init
 *     -Dpthread_rwlockattr_destroy=wince_pthread_rwlockattr_destroy
 *     -Dpthread_rwlockattr_setpshared=wince_pthread_rwlockattr_setpshared
 *     -Dpthread_rwlockattr_getpshared=wince_pthread_rwlockattr_getpshared
 *     -Dpthread_once=wince_pthread_once
 *     -Dpthread_key_create=wince_pthread_key_create
 *     -Dpthread_key_delete=wince_pthread_key_delete
 *     -Dpthread_getspecific=wince_pthread_getspecific
 *     -Dpthread_setspecific=wince_pthread_setspecific
 *     -Dsched_yield=wince_sched_yield
 *     -Dsched_get_priority_max=wince_sched_get_priority_max
 *     -Dsched_get_priority_min=wince_sched_get_priority_min
 *     -Dclock_gettime=wince_clock_gettime
 *     -D__errno_location=wince_errno_location"
 *   clang -std=c11 -Wall -Wextra $RENAMES -I libc-min/include \
 *     -I include -I crt -c libc-min/src/pthread.c -o /tmp/pthread_host.o
 *   clang -std=c11 -Wall -Wextra $RENAMES -I libc-min/include \
 *     -I include -I crt -c libc-min/src/errno.c -o /tmp/errno_host.o
 *   clang -std=c11 -Wall -Wextra -c libc-min/tests/host_wince_shim.c \
 *     -o /tmp/host_wince_shim.o
 *   clang -std=c11 -Wall -Wextra $RENAMES \
 *     -c libc-min/tests/host_pthread_test.c -o /tmp/host_pthread_test.o
 *   clang /tmp/pthread_host.o /tmp/errno_host.o /tmp/host_wince_shim.o \
 *     /tmp/host_pthread_test.o -o /tmp/host_pthread_test -lpthread
 *   /tmp/host_pthread_test
 */

#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../include/pthread.h"

extern int host_shim_virtualquery_fails;
extern int host_shim_emutls_registrations;
extern int host_shim_emutls_rejections;
void __wince_pthread_init_main(void);
int *wince_errno_location(void);
int wince_clock_gettime(int clk, struct timespec *ts);
#define werrno (*wince_errno_location())

static int fails;
#define CHECK(c)                                                               \
  do {                                                                         \
    if (!(c)) {                                                                \
      printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                       \
      fails++;                                                                 \
    }                                                                          \
  } while (0)

static void sleep_ms(int ms) {
  struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
}

static struct timespec deadline_ms(clockid_t clk, int ms) {
  struct timespec ts;
  clock_gettime(clk, &ts);
  ts.tv_sec += ms / 1000;
  ts.tv_nsec += (long)(ms % 1000) * 1000000L;
  if (ts.tv_nsec >= 1000000000L) {
    ts.tv_sec++;
    ts.tv_nsec -= 1000000000L;
  }
  return ts;
}

/* --- mutex counter + errno/key separation --- */
static pthread_mutex_t counter_mutex = PTHREAD_MUTEX_INITIALIZER;
static long counter;
static pthread_key_t test_key;
static volatile int key_dtor_calls;
static volatile int key_dtor_rounds;

static void key_destructor(void *value) {
  __atomic_add_fetch(&key_dtor_calls, 1, __ATOMIC_SEQ_CST);
  if (value == (void *)(uintptr_t)0xABCD) {
    /* Set a new value once: destructor must run a second round. */
    __atomic_add_fetch(&key_dtor_rounds, 1, __ATOMIC_SEQ_CST);
    pthread_setspecific(test_key, (void *)(uintptr_t)0x1234);
  }
}

struct worker_arg {
  int id;
  int errno_seen;
  void *key_seen;
  pthread_t self;
};

static void *counter_worker(void *param) {
  struct worker_arg *arg = (struct worker_arg *)param;
  arg->self = pthread_self();
  werrno = 1000 + arg->id;
  pthread_setspecific(test_key, (void *)(uintptr_t)0xABCD);
  for (int i = 0; i < 10000; i++) {
    pthread_mutex_lock(&counter_mutex);
    counter++;
    pthread_mutex_unlock(&counter_mutex);
  }
  sleep_ms(10);
  arg->errno_seen = werrno;
  arg->key_seen = pthread_getspecific(test_key);
  return (void *)(uintptr_t)(arg->id * 7);
}

/* --- condvar queue --- */
static pthread_mutex_t queue_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t queue_cond = PTHREAD_COND_INITIALIZER;
static int queue_value;
static int queue_ready;
static int broadcast_woken;
static pthread_mutex_t broadcast_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t broadcast_cond = PTHREAD_COND_INITIALIZER;
static int broadcast_go;

static void *consumer(void *param) {
  (void)param;
  pthread_mutex_lock(&queue_mutex);
  while (!queue_ready)
    pthread_cond_wait(&queue_cond, &queue_mutex);
  int v = queue_value;
  pthread_mutex_unlock(&queue_mutex);
  return (void *)(uintptr_t)v;
}

static void *broadcast_waiter(void *param) {
  (void)param;
  pthread_mutex_lock(&broadcast_mutex);
  while (!broadcast_go)
    pthread_cond_wait(&broadcast_cond, &broadcast_mutex);
  broadcast_woken++;
  pthread_mutex_unlock(&broadcast_mutex);
  return NULL;
}

/* --- rwlock --- */
static pthread_rwlock_t rwlock = PTHREAD_RWLOCK_INITIALIZER;
static volatile int readers_inside;
static volatile int max_readers_inside;
static volatile int writer_inside;
static volatile int rw_violation;

static void *reader(void *param) {
  (void)param;
  for (int i = 0; i < 200; i++) {
    pthread_rwlock_rdlock(&rwlock);
    if (writer_inside)
      rw_violation = 1;
    int n = __atomic_add_fetch(&readers_inside, 1, __ATOMIC_SEQ_CST);
    int cur = max_readers_inside;
    while (n > cur &&
           !__atomic_compare_exchange_n(&max_readers_inside, &cur, n, 0,
                                        __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
      ;
    sleep_ms(1);
    __atomic_sub_fetch(&readers_inside, 1, __ATOMIC_SEQ_CST);
    pthread_rwlock_unlock(&rwlock);
  }
  return NULL;
}

static void *writer(void *param) {
  (void)param;
  for (int i = 0; i < 50; i++) {
    pthread_rwlock_wrlock(&rwlock);
    if (readers_inside != 0 || writer_inside)
      rw_violation = 1;
    writer_inside = 1;
    sleep_ms(1);
    writer_inside = 0;
    pthread_rwlock_unlock(&rwlock);
  }
  return NULL;
}

/* --- once --- */
static pthread_once_t once_control = PTHREAD_ONCE_INIT;
static volatile int once_calls;
static void once_init(void) {
  __atomic_add_fetch(&once_calls, 1, __ATOMIC_SEQ_CST);
  sleep_ms(5);
}
static void *once_worker(void *param) {
  (void)param;
  pthread_once(&once_control, once_init);
  return NULL;
}

/* --- detach / exit / cleanup --- */
static volatile int detached_done;
static void *detached_worker(void *param) {
  (void)param;
  sleep_ms(20);
  detached_done = 1;
  return NULL;
}
static volatile int cleanup_ran;
static void cleanup_fn(void *param) {
  (void)param;
  cleanup_ran = 1;
}
static void *exit_worker(void *param) {
  (void)param;
  pthread_cleanup_push(cleanup_fn, NULL);
  pthread_exit((void *)(uintptr_t)99);
  pthread_cleanup_pop(0);
  return NULL;
}

/* --- deep stack: pthread_self/errno must survive recursion --- */
static pthread_t deep_expected_self;
static int deep_ok;
static void recurse(int depth) {
  volatile char frame[1024];
  frame[0] = (char)depth;
  frame[1023] = (char)depth;
  if (depth > 0) {
    recurse(depth - 1);
  } else {
    deep_ok = pthread_equal(pthread_self(), deep_expected_self) &&
              werrno == 4242;
  }
  if (frame[0] != (char)depth)
    deep_ok = 0;
}
static void *deep_worker(void *param) {
  (void)param;
  deep_expected_self = pthread_self();
  werrno = 4242;
  recurse(48); /* ~48KiB of stack */
  return NULL;
}

int main(void) {
  __wince_pthread_init_main();
  werrno = 555;
  CHECK(pthread_key_create(&test_key, key_destructor) == 0);
  pthread_setspecific(test_key, (void *)(uintptr_t)0x7777);

  /* create/join + mutex contention + errno/key separation */
  enum { NWORKERS = 4 };
  pthread_t threads[NWORKERS];
  struct worker_arg args[NWORKERS];
  int registrations_before = host_shim_emutls_registrations;
  for (int i = 0; i < NWORKERS; i++) {
    args[i].id = i;
    args[i].errno_seen = -1;
    args[i].key_seen = NULL;
    CHECK(pthread_create(&threads[i], NULL, counter_worker, &args[i]) == 0);
  }
  for (int i = 0; i < NWORKERS; i++) {
    void *retval = NULL;
    CHECK(pthread_join(threads[i], &retval) == 0);
    CHECK((uintptr_t)retval == (uintptr_t)(i * 7));
    CHECK(args[i].errno_seen == 1000 + i);
    CHECK(args[i].key_seen == (void *)(uintptr_t)0xABCD);
    CHECK(!pthread_equal(args[i].self, pthread_self()));
  }
  CHECK(counter == NWORKERS * 10000L);
  CHECK(werrno == 555);
  CHECK(pthread_getspecific(test_key) == (void *)(uintptr_t)0x7777);
  /* Each worker registered its stack range with emutls (shim), and
   * key destructors ran (two rounds each) at thread exit.  Join
   * returns after done_event, which is set after destructors. */
  CHECK(host_shim_emutls_registrations >= registrations_before + NWORKERS);
  CHECK(key_dtor_calls == NWORKERS * 2);
  CHECK(key_dtor_rounds == NWORKERS);

  /* recursive + errorcheck + trylock + non-owner unlock */
  pthread_mutexattr_t mattr;
  pthread_mutexattr_init(&mattr);
  pthread_mutexattr_settype(&mattr, PTHREAD_MUTEX_RECURSIVE);
  pthread_mutex_t recursive;
  CHECK(pthread_mutex_init(&recursive, &mattr) == 0);
  CHECK(pthread_mutex_lock(&recursive) == 0);
  CHECK(pthread_mutex_lock(&recursive) == 0);
  CHECK(pthread_mutex_unlock(&recursive) == 0);
  CHECK(pthread_mutex_trylock(&recursive) == 0); /* still ours */
  CHECK(pthread_mutex_unlock(&recursive) == 0);
  CHECK(pthread_mutex_unlock(&recursive) == 0);
  CHECK(pthread_mutex_destroy(&recursive) == 0);

  pthread_mutexattr_settype(&mattr, PTHREAD_MUTEX_ERRORCHECK);
  pthread_mutex_t errorcheck;
  CHECK(pthread_mutex_init(&errorcheck, &mattr) == 0);
  CHECK(pthread_mutex_lock(&errorcheck) == 0);
  CHECK(pthread_mutex_lock(&errorcheck) == EDEADLK);
  CHECK(pthread_mutex_unlock(&errorcheck) == 0);
  CHECK(pthread_mutex_unlock(&errorcheck) == EPERM);
  CHECK(pthread_mutex_destroy(&errorcheck) == 0);
  pthread_mutexattr_destroy(&mattr);

  /* counter_mutex is NORMAL, which behaves as recursive on WinCE
   * (documented deviation), so a timedlock by the owner succeeds
   * immediately instead of timing out. */
  CHECK(pthread_mutex_lock(&counter_mutex) == 0);
  struct timespec dl = deadline_ms(CLOCK_REALTIME, 30);
  CHECK(pthread_mutex_timedlock(&counter_mutex, &dl) == 0);
  pthread_mutex_unlock(&counter_mutex);
  pthread_mutex_unlock(&counter_mutex);

  /* condvar signal + broadcast + timedwait timeout */
  pthread_t consumer_thread;
  CHECK(pthread_create(&consumer_thread, NULL, consumer, NULL) == 0);
  sleep_ms(20);
  pthread_mutex_lock(&queue_mutex);
  queue_value = 1234;
  queue_ready = 1;
  pthread_cond_signal(&queue_cond);
  pthread_mutex_unlock(&queue_mutex);
  void *consumer_retval = NULL;
  CHECK(pthread_join(consumer_thread, &consumer_retval) == 0);
  CHECK((uintptr_t)consumer_retval == 1234);

  pthread_t waiters[3];
  for (int i = 0; i < 3; i++)
    CHECK(pthread_create(&waiters[i], NULL, broadcast_waiter, NULL) == 0);
  sleep_ms(30);
  pthread_mutex_lock(&broadcast_mutex);
  broadcast_go = 1;
  pthread_cond_broadcast(&broadcast_cond);
  pthread_mutex_unlock(&broadcast_mutex);
  for (int i = 0; i < 3; i++)
    CHECK(pthread_join(waiters[i], NULL) == 0);
  CHECK(broadcast_woken == 3);

  pthread_mutex_lock(&queue_mutex);
  dl = deadline_ms(CLOCK_REALTIME, 30);
  CHECK(pthread_cond_timedwait(&queue_cond, &queue_mutex, &dl) == ETIMEDOUT);
  pthread_mutex_unlock(&queue_mutex);

  /* condvar with monotonic clock */
  pthread_condattr_t cattr;
  pthread_condattr_init(&cattr);
  CHECK(pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC) == 0);
  pthread_cond_t mono_cond;
  CHECK(pthread_cond_init(&mono_cond, &cattr) == 0);
  pthread_mutex_lock(&queue_mutex);
  dl = deadline_ms(CLOCK_MONOTONIC, 30);
  CHECK(pthread_cond_timedwait(&mono_cond, &queue_mutex, &dl) == ETIMEDOUT);
  pthread_mutex_unlock(&queue_mutex);
  CHECK(pthread_cond_destroy(&mono_cond) == 0);
  pthread_condattr_destroy(&cattr);

  /* rwlock readers/writers */
  pthread_t rw_threads[6];
  for (int i = 0; i < 4; i++)
    CHECK(pthread_create(&rw_threads[i], NULL, reader, NULL) == 0);
  for (int i = 4; i < 6; i++)
    CHECK(pthread_create(&rw_threads[i], NULL, writer, NULL) == 0);
  for (int i = 0; i < 6; i++)
    CHECK(pthread_join(rw_threads[i], NULL) == 0);
  CHECK(rw_violation == 0);
  CHECK(max_readers_inside >= 2);
  CHECK(pthread_rwlock_wrlock(&rwlock) == 0);
  CHECK(pthread_rwlock_tryrdlock(&rwlock) == EBUSY);
  dl = deadline_ms(CLOCK_REALTIME, 30);
  CHECK(pthread_rwlock_timedrdlock(&rwlock, &dl) == ETIMEDOUT);
  CHECK(pthread_rwlock_unlock(&rwlock) == 0);
  CHECK(pthread_rwlock_trywrlock(&rwlock) == 0);
  CHECK(pthread_rwlock_unlock(&rwlock) == 0);

  /* once */
  pthread_t once_threads[8];
  for (int i = 0; i < 8; i++)
    CHECK(pthread_create(&once_threads[i], NULL, once_worker, NULL) == 0);
  for (int i = 0; i < 8; i++)
    CHECK(pthread_join(once_threads[i], NULL) == 0);
  CHECK(once_calls == 1);

  /* detach + pthread_exit + cleanup */
  pthread_t detached;
  CHECK(pthread_create(&detached, NULL, detached_worker, NULL) == 0);
  CHECK(pthread_detach(detached) == 0);
  for (int i = 0; i < 100 && !detached_done; i++)
    sleep_ms(10);
  CHECK(detached_done == 1);

  pthread_t exiting;
  CHECK(pthread_create(&exiting, NULL, exit_worker, NULL) == 0);
  void *exit_retval = NULL;
  CHECK(pthread_join(exiting, &exit_retval) == 0);
  CHECK((uintptr_t)exit_retval == 99);
  CHECK(cleanup_ran == 1);

  /* join self / detach main are errors, not hangs */
  CHECK(pthread_join(pthread_self(), NULL) == EDEADLK);
  CHECK(pthread_detach(pthread_self()) == EINVAL);

  /* deep stack with exact VirtualQuery extent */
  pthread_t deep;
  CHECK(pthread_create(&deep, NULL, deep_worker, NULL) == 0);
  CHECK(pthread_join(deep, NULL) == 0);
  CHECK(deep_ok == 1);

  /* deep stack with the estimate fallback (VirtualQuery fails) */
  host_shim_virtualquery_fails = 1;
  deep_ok = 0;
  CHECK(pthread_create(&deep, NULL, deep_worker, NULL) == 0);
  CHECK(pthread_join(deep, NULL) == 0);
  CHECK(deep_ok == 1);
  host_shim_virtualquery_fails = 0;

  CHECK(pthread_key_delete(test_key) == 0);
  printf(fails ? "HOST PTHREAD TEST FAIL (%d)\n" : "HOST PTHREAD TEST PASS\n",
         fails);
  return fails != 0;
}
