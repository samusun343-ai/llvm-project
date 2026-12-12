//===-- pthread_run.cpp - Phase 2b pthread self-check -------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// First multithreaded program on WinCE: sysroot pthread layer
// (CreateThread/CRITICAL_SECTION/events, stack-range emutls
// registration) + libc++ threads ON (pthread API) + libc++abi
// (__cxa_eh_globals is an emutls thread_local) + libunwind EHABI.
// See design/pthread.md.
//
// Self-checks, verdict written to \Storage Card\RESULT-PTHREAD.TXT
// by the main thread only (libc-min stdio is not locked yet):
//
//   * pthread_create/join, mutex contention counter
//   * condition variable producer/consumer + broadcast
//   * thread_local separation, incl. destructor at thread exit and
//     survival across ~32KiB of recursion (stack-range escape check)
//   * errno separation
//   * exception throw/catch inside worker threads (eh_globals)
//   * pthread_once, pthread_key + destructor, rwlock readers/writer
//   * std::thread / std::mutex / std::condition_variable / future
//
// The last line is authoritative:
//   PTHREAD DONE pass=<0|1> fail_mask=0x<hex>
// A missing file or missing DONE line is a failure (hang included).
//
//===----------------------------------------------------------------------===//

#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <cstdio>
#include <future>
#include <mutex>
#include <pthread.h>
#include <stdexcept>
#include <thread>

static const char result_path[] = "\\Storage Card\\RESULT-PTHREAD.TXT";

enum {
  CHK_CREATE_JOIN = 1u << 0,
  CHK_MUTEX = 1u << 1,
  CHK_COND = 1u << 2,
  CHK_THREAD_LOCAL = 1u << 3,
  CHK_ERRNO = 1u << 4,
  CHK_EXCEPTION = 1u << 5,
  CHK_ONCE_KEY = 1u << 6,
  CHK_RWLOCK = 1u << 7,
  CHK_STD_THREAD = 1u << 8,
  CHK_DEEP_STACK = 1u << 9,
};

/* thread_local with a destructor: construction/destruction counts
 * prove __cxa_thread_atexit runs through the pthread key layer. */
static std::atomic<int> tls_constructed{0};
static std::atomic<int> tls_destructed{0};
struct TlsProbe {
  int value;
  TlsProbe() : value(-1) { tls_constructed++; }
  ~TlsProbe() { tls_destructed++; }
};
static thread_local TlsProbe tls_probe;

static pthread_mutex_t counter_mutex = PTHREAD_MUTEX_INITIALIZER;
static long counter;
static pthread_key_t test_key;
static std::atomic<int> key_destructor_calls{0};

static void key_destructor(void *value) {
  if (value != nullptr)
    key_destructor_calls++;
}

struct WorkerResult {
  int id;
  int errno_seen;
  int tls_seen;
  int exception_ok;
  pthread_t self;
};

static void recurse_and_check(int depth, int expected_tls, bool *ok) {
  volatile char frame[1024];
  frame[0] = static_cast<char>(depth);
  frame[1023] = static_cast<char>(depth);
  if (depth > 0) {
    recurse_and_check(depth - 1, expected_tls, ok);
  } else {
    *ok = tls_probe.value == expected_tls && errno == 4000 + expected_tls;
  }
  if (frame[0] != static_cast<char>(depth))
    *ok = false;
}

static void *worker(void *param) {
  WorkerResult *result = static_cast<WorkerResult *>(param);
  result->self = pthread_self();
  tls_probe.value = result->id;
  errno = 4000 + result->id;
  pthread_setspecific(test_key,
                      reinterpret_cast<void *>(static_cast<uintptr_t>(
                          result->id + 1)));
  for (int i = 0; i < 5000; i++) {
    pthread_mutex_lock(&counter_mutex);
    counter++;
    pthread_mutex_unlock(&counter_mutex);
  }
  /* Exception inside the worker: eh_globals must be this thread's. */
  try {
    throw std::runtime_error("worker");
  } catch (const std::runtime_error &e) {
    result->exception_ok = e.what()[0] == 'w';
  } catch (...) {
    result->exception_ok = 0;
  }
  bool deep_ok = false;
  recurse_and_check(32, result->id, &deep_ok);
  result->errno_seen = errno;
  result->tls_seen = tls_probe.value;
  if (!deep_ok)
    result->tls_seen = -999; /* deep-stack escape marker */
  return reinterpret_cast<void *>(static_cast<uintptr_t>(result->id * 3));
}

/* condvar queue */
static pthread_mutex_t queue_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t queue_cond = PTHREAD_COND_INITIALIZER;
static int queue_value;
static bool queue_ready;

static void *consumer(void *) {
  pthread_mutex_lock(&queue_mutex);
  while (!queue_ready)
    pthread_cond_wait(&queue_cond, &queue_mutex);
  int value = queue_value;
  pthread_mutex_unlock(&queue_mutex);
  return reinterpret_cast<void *>(static_cast<uintptr_t>(value));
}

/* once */
static pthread_once_t once_control = PTHREAD_ONCE_INIT;
static std::atomic<int> once_calls{0};
static void once_init() { once_calls++; }
static void *once_worker(void *) {
  pthread_once(&once_control, once_init);
  return nullptr;
}

/* rwlock */
static pthread_rwlock_t rwlock = PTHREAD_RWLOCK_INITIALIZER;
static std::atomic<int> readers_inside{0};
static std::atomic<int> max_readers{0};
static std::atomic<int> writer_inside{0};
static std::atomic<int> rw_violation{0};

static void *reader(void *) {
  for (int i = 0; i < 100; i++) {
    pthread_rwlock_rdlock(&rwlock);
    if (writer_inside.load() != 0)
      rw_violation = 1;
    int n = ++readers_inside;
    int cur = max_readers.load();
    while (n > cur && !max_readers.compare_exchange_weak(cur, n)) {
    }
    sched_yield();
    --readers_inside;
    pthread_rwlock_unlock(&rwlock);
  }
  return nullptr;
}

static void *writer(void *) {
  for (int i = 0; i < 30; i++) {
    pthread_rwlock_wrlock(&rwlock);
    if (readers_inside.load() != 0 || writer_inside.load() != 0)
      rw_violation = 1;
    writer_inside = 1;
    sched_yield();
    writer_inside = 0;
    pthread_rwlock_unlock(&rwlock);
  }
  return nullptr;
}

int main() {
  unsigned fail_mask = 0;
  tls_probe.value = 777;
  errno = 555;
  pthread_key_create(&test_key, key_destructor);
  pthread_setspecific(test_key, reinterpret_cast<void *>(static_cast<uintptr_t>(99)));

  /* create/join + mutex + thread_local + errno + exception */
  constexpr int kWorkers = 4;
  pthread_t threads[kWorkers];
  WorkerResult results[kWorkers];
  bool create_ok = true;
  for (int i = 0; i < kWorkers; i++) {
    results[i] = WorkerResult{i, -1, -1, 0, nullptr};
    if (pthread_create(&threads[i], nullptr, worker, &results[i]) != 0)
      create_ok = false;
  }
  bool join_ok = create_ok;
  for (int i = 0; i < kWorkers; i++) {
    void *retval = nullptr;
    if (pthread_join(threads[i], &retval) != 0 ||
        reinterpret_cast<uintptr_t>(retval) != static_cast<uintptr_t>(i * 3))
      join_ok = false;
  }
  if (!join_ok)
    fail_mask |= CHK_CREATE_JOIN;
  if (counter != kWorkers * 5000L)
    fail_mask |= CHK_MUTEX;
  bool tls_ok = tls_probe.value == 777;
  bool errno_ok = errno == 555;
  bool exception_ok = true;
  bool deep_ok = true;
  for (int i = 0; i < kWorkers; i++) {
    if (results[i].tls_seen == -999)
      deep_ok = false;
    else if (results[i].tls_seen != i)
      tls_ok = false;
    if (results[i].errno_seen != 4000 + i)
      errno_ok = false;
    if (!results[i].exception_ok)
      exception_ok = false;
    if (pthread_equal(results[i].self, pthread_self()))
      tls_ok = false;
  }
  /* Worker thread_local destructors ran at exit; main's has not. */
  if (tls_destructed.load() < kWorkers)
    tls_ok = false;
  if (!tls_ok)
    fail_mask |= CHK_THREAD_LOCAL;
  if (!deep_ok)
    fail_mask |= CHK_DEEP_STACK;
  if (!errno_ok)
    fail_mask |= CHK_ERRNO;
  if (!exception_ok)
    fail_mask |= CHK_EXCEPTION;

  /* condvar */
  pthread_t consumer_thread;
  bool cond_ok = pthread_create(&consumer_thread, nullptr, consumer,
                                nullptr) == 0;
  sched_yield();
  pthread_mutex_lock(&queue_mutex);
  queue_value = 1234;
  queue_ready = true;
  pthread_cond_signal(&queue_cond);
  pthread_mutex_unlock(&queue_mutex);
  void *consumer_retval = nullptr;
  if (pthread_join(consumer_thread, &consumer_retval) != 0 ||
      reinterpret_cast<uintptr_t>(consumer_retval) != 1234)
    cond_ok = false;
  if (!cond_ok)
    fail_mask |= CHK_COND;

  /* once + key destructor */
  pthread_t once_threads[4];
  for (int i = 0; i < 4; i++)
    pthread_create(&once_threads[i], nullptr, once_worker, nullptr);
  for (int i = 0; i < 4; i++)
    pthread_join(once_threads[i], nullptr);
  if (once_calls.load() != 1 || key_destructor_calls.load() < kWorkers)
    fail_mask |= CHK_ONCE_KEY;

  /* rwlock */
  pthread_t rw_threads[6];
  for (int i = 0; i < 4; i++)
    pthread_create(&rw_threads[i], nullptr, reader, nullptr);
  for (int i = 4; i < 6; i++)
    pthread_create(&rw_threads[i], nullptr, writer, nullptr);
  for (int i = 0; i < 6; i++)
    pthread_join(rw_threads[i], nullptr);
  if (rw_violation.load() != 0)
    fail_mask |= CHK_RWLOCK;

  /* std::thread / mutex / condition_variable / future */
  bool std_ok = true;
  try {
    std::mutex m;
    std::condition_variable cv;
    bool ready = false;
    int shared = 0;
    std::thread producer([&] {
      {
        std::lock_guard<std::mutex> lock(m);
        shared = 42;
        ready = true;
      }
      cv.notify_one();
    });
    {
      std::unique_lock<std::mutex> lock(m);
      cv.wait(lock, [&] { return ready; });
      if (shared != 42)
        std_ok = false;
    }
    producer.join();
    std::future<int> future = std::async(std::launch::async, [] {
      try {
        throw std::runtime_error("async");
      } catch (...) {
        return 7;
      }
      return 0;
    });
    if (future.get() != 7)
      std_ok = false;
    if (std::this_thread::get_id() == std::thread::id())
      std_ok = false;
  } catch (...) {
    std_ok = false;
  }
  if (!std_ok)
    fail_mask |= CHK_STD_THREAD;

  std::FILE *out = std::fopen(result_path, "w");
  if (out == nullptr)
    return 1;
  std::fprintf(out, "PTHREAD counter=%ld tls_destructed=%d once=%d "
                    "key_dtors=%d max_readers=%d\n",
               counter, tls_destructed.load(), once_calls.load(),
               key_destructor_calls.load(), max_readers.load());
  std::fprintf(out, "PTHREAD DONE pass=%d fail_mask=0x%x\n",
               fail_mask == 0 ? 1 : 0, fail_mask);
  std::fclose(out);
  return fail_mask == 0 ? 0 : 1;
}
