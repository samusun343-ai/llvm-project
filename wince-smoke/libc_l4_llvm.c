/*===-- libc_l4_llvm.c - LLVM libc stage L4 check ---------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===//
 *
 * Migration stage L4 self-check (design/libc-migration.md): the
 * pthread layer (create/join/detach/exit/self/equal, mutex/cond/
 * rwlock/once/key/cleanup, attr family, spin/barrier) plus
 * sched_yield/sched_get_priority_*, over the ported libc-min
 * semantics (CRITICAL_SECTION mutex, per-waiter-event FIFO condvar/
 * rwlock, emutls stack-range registration).  Also checks what the
 * SINGLE -> PLATFORM thread-mode switch changes: File/stdio locking
 * under contention, and errno/thread_local separation between
 * threads (including after deep recursion, which is where a too
 * narrow emutls stack range would fall out).  Linked against LLVM
 * libc + libm only (build-libc-l4-llvm.sh); libc-min is not linked.
 *
 * The result file \Storage Card\RESULT-LIBC-L4-LLVM.TXT ends with
 *   LIBC-L4-LLVM DONE pass=<0|1> fail_mask=0x<hex>
 * written by the first-registered atexit handler.
 *
 * Deliberately not asserted (stage limits, see design record):
 * cancellation, process-shared objects (asserted ENOTSUP), applied
 * scheduling priorities (stored only), foreign CreateThread threads.
 *===----------------------------------------------------------------------===*/

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char result_path[] = "\\Storage Card\\RESULT-LIBC-L4-LLVM.TXT";
static const char io_path[] = "\\Storage Card\\LIBC-L4-IO.TXT";

enum {
  CHK_CREATE = 1u << 0,
  CHK_MUTEX = 1u << 1,
  CHK_COND = 1u << 2,
  CHK_RWLOCK = 1u << 3,
  CHK_ONCE_KEY = 1u << 4,
  CHK_TLS_ERRNO = 1u << 5,
  CHK_ATTR = 1u << 6,
  CHK_SCHED_SPIN_BARRIER = 1u << 7,
  CHK_STDIO_LOCK = 1u << 8,
};

static unsigned fail_mask;

static int append_line(const char *line) {
  FILE *f = fopen(result_path, "a");
  if (f == NULL)
    return -1;
  int rc = fputs(line, f);
  if (fclose(f) != 0)
    rc = EOF;
  return rc == EOF ? -1 : 0;
}


/* Stage line per check so a QEMU hang/fail localises to one check
 * (the DONE line alone did not, artifact25). */
static void stage_line(const char *name) {
  char line[96];
  snprintf(line, sizeof(line), "LIBC-L4-LLVM stage %s fail_mask=0x%x\n", name,
           fail_mask);
  append_line(line);
}

static void atexit_trailer(void) {
  char line[64];
  snprintf(line, sizeof(line), "LIBC-L4-LLVM DONE pass=%d fail_mask=0x%x\n",
           fail_mask == 0 ? 1 : 0, fail_mask);
  append_line(line);
}

static struct timespec deadline_ms(long ms, clockid_t clock_id) {
  struct timespec ts;
  clock_gettime(clock_id, &ts);
  ts.tv_sec += ms / 1000;
  ts.tv_nsec += (ms % 1000) * 1000000L;
  if (ts.tv_nsec >= 1000000000L) {
    ts.tv_sec++;
    ts.tv_nsec -= 1000000000L;
  }
  return ts;
}

/* --- create/join/detach/exit/self/equal --- */

static void *exit_with(void *arg) {
  if (pthread_equal(pthread_self(), pthread_self()) != 1)
    return (void *)(uintptr_t)0xbad;
  pthread_exit(arg);
  return NULL; /* not reached */
}

static volatile int detached_ran;
static void *detached_fn(void *arg) {
  (void)arg;
  detached_ran = 1;
  return NULL;
}

static void check_create(void) {
  pthread_t th;
  void *retval = NULL;
  if (pthread_create(&th, NULL, exit_with, (void *)(uintptr_t)42) != 0)
    goto fail;
  if (pthread_equal(th, pthread_self()) != 0)
    goto fail;
  if (pthread_join(th, &retval) != 0 || retval != (void *)(uintptr_t)42)
    goto fail;
  if (pthread_join(th, NULL) == 0) /* already joined */
    goto fail;
  if (pthread_join(pthread_self(), NULL) != EDEADLK)
    goto fail;

  pthread_attr_t attr;
  if (pthread_attr_init(&attr) != 0 ||
      pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) != 0 ||
      pthread_create(&th, &attr, detached_fn, NULL) != 0)
    goto fail;
  pthread_attr_destroy(&attr);
  for (int i = 0; i < 200 && !detached_ran; i++) {
    struct timespec ts = {0, 10 * 1000 * 1000};
    nanosleep(&ts, NULL);
  }
  if (!detached_ran)
    goto fail;
  if (sched_yield() != 0)
    goto fail;
  return;
fail:
  fail_mask |= CHK_CREATE;
}

/* --- mutex --- */

static pthread_mutex_t counter_mutex = PTHREAD_MUTEX_INITIALIZER;
static long counter;
static void *bump(void *arg) {
  long n = (long)(uintptr_t)arg;
  for (long i = 0; i < n; i++) {
    if (pthread_mutex_lock(&counter_mutex) != 0)
      return (void *)(uintptr_t)1;
    counter++;
    if (pthread_mutex_unlock(&counter_mutex) != 0)
      return (void *)(uintptr_t)1;
  }
  return NULL;
}

static void check_mutex(void) {
  pthread_t th[4];
  counter = 0;
  for (int i = 0; i < 4; i++)
    if (pthread_create(&th[i], NULL, bump, (void *)(uintptr_t)10000) != 0)
      goto fail;
  for (int i = 0; i < 4; i++) {
    void *r = NULL;
    if (pthread_join(th[i], &r) != 0 || r != NULL)
      goto fail;
  }
  if (counter != 40000)
    goto fail;

  /* NORMAL is recursive on WinCE (documented deviation). */
  if (pthread_mutex_lock(&counter_mutex) != 0 ||
      pthread_mutex_lock(&counter_mutex) != 0 ||
      pthread_mutex_trylock(&counter_mutex) != 0 ||
      pthread_mutex_unlock(&counter_mutex) != 0 ||
      pthread_mutex_unlock(&counter_mutex) != 0 ||
      pthread_mutex_unlock(&counter_mutex) != 0)
    goto fail;
  if (pthread_mutex_unlock(&counter_mutex) != EPERM)
    goto fail;

  pthread_mutex_t m;
  pthread_mutexattr_t ma;
  if (pthread_mutexattr_init(&ma) != 0 ||
      pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_ERRORCHECK) != 0 ||
      pthread_mutex_init(&m, &ma) != 0)
    goto fail;
  pthread_mutexattr_destroy(&ma);
  if (pthread_mutex_lock(&m) != 0 ||
      pthread_mutex_lock(&m) != EDEADLK ||
      pthread_mutex_unlock(&m) != 0)
    goto fail;
  struct timespec past = deadline_ms(-1000, CLOCK_REALTIME);
  if (pthread_mutex_lock(&m) != 0)
    goto fail;
  /* Timed lock from the owner recurses (NORMAL/ERRORCHECK check is
   * on lock; the timed path goes through trylock).  Use a second
   * mutex held by nobody for the timeout shape instead: */
  pthread_mutex_t m2 = PTHREAD_MUTEX_INITIALIZER;
  if (pthread_mutex_timedlock(&m2, &past) != 0 ||
      pthread_mutex_unlock(&m2) != 0 ||
      pthread_mutex_destroy(&m2) != 0)
    goto fail;
  if (pthread_mutex_unlock(&m) != 0 || pthread_mutex_destroy(&m) != 0)
    goto fail;
  if (pthread_mutex_destroy(&counter_mutex) != 0)
    goto fail;
  return;
fail:
  fail_mask |= CHK_MUTEX;
}

/* --- cond --- */

static pthread_mutex_t cond_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
static int cond_ready;
static void *signaler(void *arg) {
  (void)arg;
  struct timespec ts = {0, 50 * 1000 * 1000};
  nanosleep(&ts, NULL);
  pthread_mutex_lock(&cond_mutex);
  cond_ready = 1;
  pthread_cond_broadcast(&cond);
  pthread_mutex_unlock(&cond_mutex);
  return NULL;
}

static void check_cond(void) {
  pthread_t th;
  cond_ready = 0;
  if (pthread_create(&th, NULL, signaler, NULL) != 0)
    goto fail;
  pthread_mutex_lock(&cond_mutex);
  while (!cond_ready)
    if (pthread_cond_wait(&cond, &cond_mutex) != 0)
      goto fail_unlock;
  pthread_mutex_unlock(&cond_mutex);
  if (pthread_join(th, NULL) != 0)
    goto fail;

  /* Timed wait that must time out, on both clocks. */
  pthread_mutex_lock(&cond_mutex);
  struct timespec past = deadline_ms(-1000, CLOCK_REALTIME);
  if (pthread_cond_timedwait(&cond, &cond_mutex, &past) != ETIMEDOUT)
    goto fail_unlock;
  struct timespec past_mono = deadline_ms(-1000, CLOCK_MONOTONIC);
  if (pthread_cond_clockwait(&cond, &cond_mutex, CLOCK_MONOTONIC,
                             &past_mono) != ETIMEDOUT)
    goto fail_unlock;
  pthread_mutex_unlock(&cond_mutex);
  if (pthread_cond_signal(&cond) != 0 ||
      pthread_cond_destroy(&cond) != 0 ||
      pthread_mutex_destroy(&cond_mutex) != 0)
    goto fail;
  return;
fail_unlock:
  pthread_mutex_unlock(&cond_mutex);
fail:
  fail_mask |= CHK_COND;
}

/* --- rwlock --- */

static pthread_rwlock_t rw = PTHREAD_RWLOCK_INITIALIZER;
static volatile int rw_value;
static void *reader(void *arg) {
  (void)arg;
  for (int i = 0; i < 1000; i++) {
    if (pthread_rwlock_rdlock(&rw) != 0)
      return (void *)(uintptr_t)1;
    int v = rw_value;
    if (v < 0 || v > 1000)
      return (void *)(uintptr_t)1;
    if (pthread_rwlock_unlock(&rw) != 0)
      return (void *)(uintptr_t)1;
  }
  return NULL;
}

static void check_rwlock(void) {
  pthread_t th[3];
  rw_value = 0;
  for (int i = 0; i < 3; i++)
    if (pthread_create(&th[i], NULL, reader, NULL) != 0)
      goto fail;
  for (int i = 0; i < 1000; i++) {
    if (pthread_rwlock_wrlock(&rw) != 0)
      goto fail;
    rw_value++;
    if (pthread_rwlock_unlock(&rw) != 0)
      goto fail;
  }
  for (int i = 0; i < 3; i++) {
    void *r = NULL;
    if (pthread_join(th[i], &r) != 0 || r != NULL)
      goto fail;
  }
  if (rw_value != 1000)
    goto fail;
  if (pthread_rwlock_tryrdlock(&rw) != 0 ||
      pthread_rwlock_trywrlock(&rw) != EBUSY ||
      pthread_rwlock_unlock(&rw) != 0)
    goto fail;
  struct timespec past = deadline_ms(-1000, CLOCK_REALTIME);
  if (pthread_rwlock_timedrdlock(&rw, &past) != 0 ||
      pthread_rwlock_unlock(&rw) != 0 ||
      pthread_rwlock_destroy(&rw) != 0)
    goto fail;
  return;
fail:
  fail_mask |= CHK_RWLOCK;
}

/* --- once / key / cleanup --- */

static pthread_once_t once = PTHREAD_ONCE_INIT;
static volatile int once_count;
static void once_init(void) { once_count++; }
static void *once_fn(void *arg) {
  (void)arg;
  pthread_once(&once, once_init);
  return NULL;
}

static pthread_key_t key;
static volatile int key_dtor_rounds;
static void key_dtor(void *value) {
  /* Re-arm once: the second round must also run (4-round rule). */
  if (value == (void *)(uintptr_t)1) {
    key_dtor_rounds++;
    pthread_setspecific(key, (void *)(uintptr_t)2);
  } else if (value == (void *)(uintptr_t)2) {
    key_dtor_rounds++;
  }
}
static void *key_fn(void *arg) {
  (void)arg;
  if (pthread_getspecific(key) != NULL)
    return (void *)(uintptr_t)1;
  if (pthread_setspecific(key, (void *)(uintptr_t)1) != 0 ||
      pthread_getspecific(key) != (void *)(uintptr_t)1)
    return (void *)(uintptr_t)1;
  return NULL;
}

static volatile int cleanup_ran;
static void cleanup_handler(void *arg) {
  if (arg == (void *)(uintptr_t)7)
    cleanup_ran = 1;
}
static void *cleanup_fn(void *arg) {
  (void)arg;
  pthread_cleanup_push(cleanup_handler, (void *)(uintptr_t)7);
  pthread_exit(NULL);
  pthread_cleanup_pop(0); /* not reached; keeps the macro paired */
  return NULL;
}

static void check_once_key(void) {
  pthread_t th[4];
  once_count = 0;
  for (int i = 0; i < 4; i++)
    if (pthread_create(&th[i], NULL, once_fn, NULL) != 0)
      goto fail;
  for (int i = 0; i < 4; i++)
    if (pthread_join(th[i], NULL) != 0)
      goto fail;
  if (pthread_once(&once, once_init) != 0 || once_count != 1)
    goto fail;

  key_dtor_rounds = 0;
  if (pthread_key_create(&key, key_dtor) != 0)
    goto fail;
  if (pthread_setspecific(key, (void *)(uintptr_t)99) != 0 ||
      pthread_getspecific(key) != (void *)(uintptr_t)99)
    goto fail;
  if (pthread_create(&th[0], NULL, key_fn, NULL) != 0 ||
      pthread_join(th[0], NULL) != 0)
    goto fail;
  /* Main thread's value is untouched by the child's, and the
   * child's destructor ran two rounds at exit. */
  if (pthread_getspecific(key) != (void *)(uintptr_t)99 ||
      key_dtor_rounds != 2)
    goto fail;
  if (pthread_key_delete(key) != 0 || pthread_getspecific(key) != NULL)
    goto fail;

  cleanup_ran = 0;
  if (pthread_create(&th[0], NULL, cleanup_fn, NULL) != 0 ||
      pthread_join(th[0], NULL) != 0 || !cleanup_ran)
    goto fail;
  return;
fail:
  fail_mask |= CHK_ONCE_KEY;
}

/* --- thread_local + errno separation --- */

static _Thread_local int tls_value;
static _Thread_local char tls_buf[64];

static int deep_recurse(int depth) {
  char frame[1024];
  frame[0] = (char)depth;
  frame[sizeof(frame) - 1] = (char)(depth + 1);
  if (depth <= 0)
    return tls_value + errno + frame[0];
  int r = deep_recurse(depth - 1);
  return r + (frame[sizeof(frame) - 1] == (char)(depth + 1) ? 0 : 100000);
}

static volatile unsigned tls_sp_align[4];
static void *tls_fn(void *arg) {
  tls_sp_align[(long)(uintptr_t)arg] =
      (unsigned)((uintptr_t)__builtin_frame_address(0) & 7);
  long id = (long)(uintptr_t)arg;
  append_line("LIBC-L4-LLVM tls_fn entry\n");
  tls_value = (int)(1000 + id);
  append_line("LIBC-L4-LLVM tls_fn tls assign done\n");
  errno = (int)(2000 + id);
  append_line("LIBC-L4-LLVM tls_fn errno assign done\n");
  {
    char *tls_buf_ptr = tls_buf;
    append_line("LIBC-L4-LLVM tls_fn tls_buf addr done\n");
    char local_buf[64];
    snprintf(local_buf, sizeof(local_buf), "thread-x");
    append_line("LIBC-L4-LLVM tls_fn snprintf noconv done\n");
    snprintf(local_buf, sizeof(local_buf), "thread-%ld", id);
    append_line("LIBC-L4-LLVM tls_fn snprintf local done\n");
    memcpy(tls_buf_ptr, local_buf, sizeof(local_buf));
    append_line("LIBC-L4-LLVM tls_fn memcpy tls_buf done\n");
  }
  append_line("LIBC-L4-LLVM tls_fn snprintf done\n");
  /* 32 KiB of stack: the emutls range must still contain us. */
  int r = deep_recurse(32);
  append_line("LIBC-L4-LLVM tls_fn recurse done\n");
  if (r != tls_value + errno)
    return (void *)(uintptr_t)1;
  if (tls_value != 1000 + id || errno != 2000 + id)
    return (void *)(uintptr_t)1;
  char expect[64];
  snprintf(expect, sizeof(expect), "thread-%ld", id);
  if (strcmp(tls_buf, expect) != 0)
    return (void *)(uintptr_t)1;
  return NULL;
}

extern volatile unsigned __wince_pthread_debug[16];
static void check_tls_errno(void) {
  tls_value = 111;
  errno = 222;
  {
    char line[256];
    snprintf(line, sizeof(line),
             "LIBC-L4-LLVM pthread_debug exact=%u est=%u min=%u fail=%u "
             "main_reg=%u main=%x-%x child=%x-%x extent_ok=%u extent_fail=%u\n",
             __wince_pthread_debug[0], __wince_pthread_debug[1],
             __wince_pthread_debug[2], __wince_pthread_debug[3],
             __wince_pthread_debug[4], __wince_pthread_debug[5],
             __wince_pthread_debug[6], __wince_pthread_debug[7],
             __wince_pthread_debug[8], __wince_pthread_debug[9],
             __wince_pthread_debug[10]);
    append_line(line);
  }
  pthread_t th[4];
  for (long i = 0; i < 4; i++) {
    if (pthread_create(&th[i], NULL, tls_fn, (void *)(uintptr_t)i) != 0)
      goto fail;
    stage_line("tls_created");
  }
  {
    struct timespec ts = {0, 200 * 1000 * 1000};
    nanosleep(&ts, NULL);
    char line[128];
    snprintf(line, sizeof(line),
             "LIBC-L4-LLVM tls_sp_align %u %u %u %u\n", tls_sp_align[0],
             tls_sp_align[1], tls_sp_align[2], tls_sp_align[3]);
    append_line(line);
  }
  for (int i = 0; i < 4; i++) {
    void *r = NULL;
    if (pthread_join(th[i], &r) != 0 || r != NULL)
      goto fail;
    stage_line("tls_joined");
  }
  if (tls_value != 111 || errno != 222)
    goto fail;
  return;
fail:
  fail_mask |= CHK_TLS_ERRNO;
}

/* --- attr family --- */

static void check_attr(void) {
  pthread_attr_t attr;
  int iv = -1;
  size_t sv = 0;
  void *stack = (void *)(uintptr_t)1;
  struct sched_param param;
  if (pthread_attr_init(&attr) != 0)
    goto fail;
  if (pthread_attr_getdetachstate(&attr, &iv) != 0 ||
      iv != PTHREAD_CREATE_JOINABLE ||
      pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) != 0 ||
      pthread_attr_getdetachstate(&attr, &iv) != 0 ||
      iv != PTHREAD_CREATE_DETACHED ||
      pthread_attr_setdetachstate(&attr, 99) != EINVAL)
    goto fail;
  if (pthread_attr_setstacksize(&attr, PTHREAD_STACK_MIN - 1) != EINVAL ||
      pthread_attr_setstacksize(&attr, 128 * 1024) != 0 ||
      pthread_attr_getstacksize(&attr, &sv) != 0 || sv != 128 * 1024 ||
      pthread_attr_setguardsize(&attr, 4096) != 0 ||
      pthread_attr_getguardsize(&attr, &sv) != 0 || sv != 4096)
    goto fail;
  if (pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED) != 0 ||
      pthread_attr_getinheritsched(&attr, &iv) != 0 ||
      iv != PTHREAD_EXPLICIT_SCHED ||
      pthread_attr_setschedpolicy(&attr, SCHED_RR) != 0 ||
      pthread_attr_getschedpolicy(&attr, &iv) != 0 || iv != SCHED_RR)
    goto fail;
  param.sched_priority = 5;
  if (pthread_attr_setschedparam(&attr, &param) != 0 ||
      pthread_attr_getschedparam(&attr, &param) != 0 ||
      param.sched_priority != 5)
    goto fail;
  if (pthread_attr_setscope(&attr, PTHREAD_SCOPE_PROCESS) != ENOTSUP ||
      pthread_attr_setscope(&attr, PTHREAD_SCOPE_SYSTEM) != 0 ||
      pthread_attr_getscope(&attr, &iv) != 0 || iv != PTHREAD_SCOPE_SYSTEM)
    goto fail;
  if (pthread_attr_getstack(&attr, &stack, &sv) != 0 || stack != NULL ||
      sv != 128 * 1024)
    goto fail;
  if (pthread_attr_destroy(&attr) != 0)
    goto fail;

  pthread_mutexattr_t ma;
  if (pthread_mutexattr_init(&ma) != 0 ||
      pthread_mutexattr_gettype(&ma, &iv) != 0 ||
      iv != PTHREAD_MUTEX_NORMAL ||
      pthread_mutexattr_setpshared(&ma, PTHREAD_PROCESS_SHARED) != 0 ||
      pthread_mutexattr_getpshared(&ma, &iv) != 0 ||
      iv != PTHREAD_PROCESS_SHARED ||
      pthread_mutexattr_setrobust(&ma, PTHREAD_MUTEX_ROBUST) != ENOTSUP ||
      pthread_mutexattr_destroy(&ma) != 0)
    goto fail;
  /* Process-shared mutex init is rejected, not silently local. */
  pthread_mutex_t m;
  pthread_mutexattr_init(&ma);
  pthread_mutexattr_setpshared(&ma, PTHREAD_PROCESS_SHARED);
  if (pthread_mutex_init(&m, &ma) != ENOTSUP)
    goto fail;
  pthread_mutexattr_destroy(&ma);

  pthread_condattr_t ca;
  clockid_t cid = -1;
  if (pthread_condattr_init(&ca) != 0 ||
      pthread_condattr_getclock(&ca, &cid) != 0 ||
      cid != CLOCK_REALTIME ||
      pthread_condattr_setclock(&ca, CLOCK_MONOTONIC) != 0 ||
      pthread_condattr_getclock(&ca, &cid) != 0 ||
      cid != CLOCK_MONOTONIC ||
      pthread_condattr_setpshared(&ca, PTHREAD_PROCESS_PRIVATE) != 0 ||
      pthread_condattr_getpshared(&ca, &iv) != 0 ||
      iv != PTHREAD_PROCESS_PRIVATE ||
      pthread_condattr_destroy(&ca) != 0)
    goto fail;

  pthread_rwlockattr_t ra;
  if (pthread_rwlockattr_init(&ra) != 0 ||
      pthread_rwlockattr_setpshared(&ra, PTHREAD_PROCESS_PRIVATE) != 0 ||
      pthread_rwlockattr_getpshared(&ra, &iv) != 0 ||
      iv != PTHREAD_PROCESS_PRIVATE ||
      pthread_rwlockattr_setkind_np(&ra,
                                    PTHREAD_RWLOCK_PREFER_WRITER_NP) != 0 ||
      pthread_rwlockattr_getkind_np(&ra, &iv) != 0 ||
      iv != PTHREAD_RWLOCK_PREFER_WRITER_NP ||
      pthread_rwlockattr_destroy(&ra) != 0)
    goto fail;

  if (pthread_getcpuclockid(pthread_self(), &cid) != 0)
    goto fail;
  pthread_attr_t self_attr;
  if (pthread_getattr_np(pthread_self(), &self_attr) != 0)
    goto fail;
  pthread_attr_destroy(&self_attr);
  return;
fail:
  fail_mask |= CHK_ATTR;
}

/* --- sched / spin / barrier / names --- */

static pthread_spinlock_t spin;
static long spin_counter;
static void *spin_fn(void *arg) {
  (void)arg;
  for (int i = 0; i < 10000; i++) {
    if (pthread_spin_lock(&spin) != 0)
      return (void *)(uintptr_t)1;
    spin_counter++;
    if (pthread_spin_unlock(&spin) != 0)
      return (void *)(uintptr_t)1;
  }
  return NULL;
}

static pthread_barrier_t barrier;
static volatile int barrier_phase[4];
static void *barrier_fn(void *arg) {
  long id = (long)(uintptr_t)arg;
  barrier_phase[id] = 1;
  int rc = pthread_barrier_wait(&barrier);
  if (rc != 0 && rc != PTHREAD_BARRIER_SERIAL_THREAD)
    return (void *)(uintptr_t)1;
  for (int i = 0; i < 4; i++)
    if (!barrier_phase[i])
      return (void *)(uintptr_t)1;
  return (void *)(uintptr_t)(rc == PTHREAD_BARRIER_SERIAL_THREAD ? 2 : 0);
}

static void check_sched_spin_barrier(void) {
  if (sched_get_priority_max(SCHED_OTHER) != 0 ||
      sched_get_priority_min(SCHED_OTHER) != 0 ||
      sched_get_priority_max(99) != -1 || errno != EINVAL)
    goto fail;

  pthread_t th[4];
  spin_counter = 0;
  if (pthread_spin_init(&spin, PTHREAD_PROCESS_PRIVATE) != 0)
    goto fail;
  for (int i = 0; i < 4; i++)
    if (pthread_create(&th[i], NULL, spin_fn, NULL) != 0)
      goto fail;
  for (int i = 0; i < 4; i++) {
    void *r = NULL;
    if (pthread_join(th[i], &r) != 0 || r != NULL)
      goto fail;
  }
  if (spin_counter != 40000 || pthread_spin_destroy(&spin) != 0)
    goto fail;

  pthread_barrierattr_t ba;
  int iv = -1;
  if (pthread_barrierattr_init(&ba) != 0 ||
      pthread_barrierattr_getpshared(&ba, &iv) != 0 ||
      iv != PTHREAD_PROCESS_PRIVATE ||
      pthread_barrierattr_destroy(&ba) != 0)
    goto fail;
  memset((void *)barrier_phase, 0, sizeof(barrier_phase));
  if (pthread_barrier_init(&barrier, NULL, 4) != 0)
    goto fail;
  int serial = 0;
  for (long i = 0; i < 4; i++)
    if (pthread_create(&th[i], NULL, barrier_fn, (void *)(uintptr_t)i) != 0)
      goto fail;
  for (int i = 0; i < 4; i++) {
    void *r = NULL;
    if (pthread_join(th[i], &r) != 0 || r == (void *)(uintptr_t)1)
      goto fail;
    if (r == (void *)(uintptr_t)2)
      serial++;
  }
  if (serial != 1 || pthread_barrier_destroy(&barrier) != 0)
    goto fail;

  char name[32];
  if (pthread_setname_np(pthread_self(), "l4-main") != 0 ||
      pthread_getname_np(pthread_self(), name, sizeof(name)) != 0 ||
      strcmp(name, "l4-main") != 0)
    goto fail;
  if (pthread_atfork(NULL, NULL, NULL) != 0)
    goto fail;
  return;
fail:
  fail_mask |= CHK_SCHED_SPIN_BARRIER;
}

/* --- stdio locking under contention (PLATFORM thread mode) --- */

static FILE *io_file;
static void *io_fn(void *arg) {
  long id = (long)(uintptr_t)arg;
  for (int i = 0; i < 200; i++) {
    flockfile(io_file);
    if (fprintf(io_file, "t%ld-%d\n", id, i) < 0) {
      funlockfile(io_file);
      return (void *)(uintptr_t)1;
    }
    funlockfile(io_file);
  }
  return NULL;
}

static void check_stdio_lock(void) {
  io_file = fopen(io_path, "w");
  if (io_file == NULL)
    goto fail;
  pthread_t th[4];
  for (long i = 0; i < 4; i++)
    if (pthread_create(&th[i], NULL, io_fn, (void *)(uintptr_t)i) != 0)
      goto fail;
  for (int i = 0; i < 4; i++) {
    void *r = NULL;
    if (pthread_join(th[i], &r) != 0 || r != NULL)
      goto fail;
  }
  if (fclose(io_file) != 0)
    goto fail;
  io_file = fopen(io_path, "r");
  if (io_file == NULL)
    goto fail;
  char line[64];
  int lines = 0;
  while (fgets(line, sizeof(line), io_file) != NULL) {
    /* Every line must be one whole record: no interleaving. */
    long id = -1;
    int seq = -1, used = 0;
    if (sscanf(line, "t%ld-%d%n", &id, &seq, &used) != 2 ||
        line[used] != '\n' || id < 0 || id > 3 || seq < 0 || seq > 199)
      goto fail;
    lines++;
  }
  fclose(io_file);
  if (lines != 800)
    goto fail;
  remove(io_path);
  return;
fail:
  fail_mask |= CHK_STDIO_LOCK;
}

int main(void) {
  atexit(atexit_trailer);
  remove(result_path);
  remove(io_path);

  check_create();
  stage_line("check_create");
  check_mutex();
  stage_line("check_mutex");
  check_cond();
  stage_line("check_cond");
  check_rwlock();
  stage_line("check_rwlock");
  check_once_key();
  stage_line("check_once_key");
  check_tls_errno();
  stage_line("check_tls_errno");
  check_attr();
  stage_line("check_attr");
  check_sched_spin_barrier();
  stage_line("check_sched_spin_barrier");
  check_stdio_lock();
  stage_line("check_stdio_lock");

  char line[96];
  snprintf(line, sizeof(line), "LIBC-L4-LLVM checks done fail_mask=0x%x\n",
           fail_mask);
  append_line(line);
  return fail_mask == 0 ? 0 : 1;
}
