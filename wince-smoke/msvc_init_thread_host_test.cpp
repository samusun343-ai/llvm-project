//===-- msvc_init_thread_host_test.cpp - host verification -----*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Host-side verification of the real runtime TU
// (wince-sysroot/crt/msvc_init_thread.cpp, stage E4 of
// design/msvc-eh-rtti.md): the coredll synchronization surface
// it uses is shimmed onto host mutex/condition-variable
// primitives with the same semantics (recursive critical
// section, manual-reset event, timed wait), and the guard
// protocol is driven exactly as clang's Microsoft-ABI codegen
// emits it, from real competing threads.  The ARM binary is
// measured on QEMU separately; this test pins the protocol
// logic (epoch numbering, abort/retry, nesting, contention)
// where it can run in CI.
//
// Run with no arguments for the protocol checks; run with
// "recurse" for the recursive-initialization check, which
// must terminate (exit code 42 from the terminate shim)
// instead of deadlocking.
//
//===----------------------------------------------------------------------===//

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <unistd.h>
#include <vector>

#include "wince_api.h"

// ---- coredll shims -------------------------------------------------------

void InitializeCriticalSection(WINCE_CRITICAL_SECTION *cs) {
  new (cs->_opaque) std::recursive_mutex();
}
void EnterCriticalSection(WINCE_CRITICAL_SECTION *cs) {
  reinterpret_cast<std::recursive_mutex *>(cs->_opaque)->lock();
}
void LeaveCriticalSection(WINCE_CRITICAL_SECTION *cs) {
  reinterpret_cast<std::recursive_mutex *>(cs->_opaque)->unlock();
}

struct FakeEvent {
  std::mutex mutex;
  std::condition_variable cond;
  bool signaled;
};
HANDLE CreateEventW(void *, BOOL, BOOL initial_state, const WCHAR *) {
  return new FakeEvent{{}, {}, initial_state != 0};
}
BOOL EventModify(HANDLE handle, DWORD action) {
  FakeEvent *event = static_cast<FakeEvent *>(handle);
  {
    std::lock_guard<std::mutex> lock(event->mutex);
    event->signaled = action == WINCE_EVENT_SET;
  }
  if (action == WINCE_EVENT_SET)
    event->cond.notify_all();
  return 1;
}
DWORD WaitForSingleObject(HANDLE handle, DWORD timeout_ms) {
  FakeEvent *event = static_cast<FakeEvent *>(handle);
  std::unique_lock<std::mutex> lock(event->mutex);
  event->cond.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                       [&] { return event->signaled; });
  return 0;
}
void Sleep(DWORD milliseconds) {
  std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}
int32_t InterlockedCompareExchange(volatile int32_t *target,
                                   int32_t exchange, int32_t comparand) {
  int32_t expected = comparand;
  __atomic_compare_exchange_n(target, &expected, exchange, false,
                              __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
  return expected;
}
int32_t InterlockedExchange(volatile int32_t *target, int32_t value) {
  return __atomic_exchange_n(target, value, __ATOMIC_SEQ_CST);
}

// The runtime calls terminate() on recursive initialization;
// make that observable as exit code 42.
void terminate() { _exit(42); }

// ---- protocol under test -------------------------------------------------

extern "C" void _Init_thread_header(int *guard);
extern "C" void _Init_thread_footer(int *guard);
extern "C" void _Init_thread_abort(int *guard);
extern "C" thread_local int _Init_thread_epoch;

static int failures;
#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
      ++failures;                                                          \
    }                                                                      \
  } while (0)

// The exact shape clang emits around a magic static.  Returns
// true if this call ran the initializer.
template <typename Init> bool guarded_init(int *guard, Init init) {
  if (*guard > _Init_thread_epoch) {
    _Init_thread_header(guard);
    if (*guard == -1) {
      try {
        init();
      } catch (...) {
        _Init_thread_abort(guard);
        throw;
      }
      _Init_thread_footer(guard);
      return true;
    }
  }
  return false;
}

int main(int argc, char **argv) {
  if (argc > 1 && std::strcmp(argv[1], "recurse") == 0) {
    static int guard;
    guarded_init(&guard, [&] {
      // Re-entering the same static's initialization is UB;
      // the runtime must terminate, not deadlock.
      guarded_init(&guard, [] {});
    });
    std::printf("FAIL: recursion returned\n");
    return 1;
  }

  // Single thread: initialize once, then the inline check
  // passes without the slow path.
  {
    static int guard;
    int inits = 0;
    CHECK(guarded_init(&guard, [&] { ++inits; }));
    CHECK(inits == 1);
    CHECK(!(guard > _Init_thread_epoch));
    CHECK(!guarded_init(&guard, [&] { ++inits; }));
    CHECK(inits == 1);
  }

  // Epoch direction regression: a thread whose epoch was
  // raised by an earlier completion must still slow-path an
  // unstarted guard (0 > epoch) and initialize it.
  {
    static int guard;
    int inits = 0;
    CHECK(guard > _Init_thread_epoch);
    CHECK(guarded_init(&guard, [&] { ++inits; }));
    CHECK(inits == 1);
  }

  // Contention: 8 threads race one guard whose initializer
  // is slow; exactly one initializes, all observe the value.
  {
    static int guard;
    static std::atomic<int> inits;
    static int value;
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
      threads.emplace_back([] {
        guarded_init(&guard, [] {
          std::this_thread::sleep_for(std::chrono::milliseconds(50));
          value = 1234;
          inits.fetch_add(1);
        });
        CHECK(value == 1234);
      });
    }
    for (auto &t : threads)
      t.join();
    CHECK(inits.load() == 1);
  }

  // Many guards raced by many threads: each initializes once.
  {
    const int kGuards = 16;
    static int guards[kGuards];
    static std::atomic<int> inits[kGuards];
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
      threads.emplace_back([] {
        for (int g = 0; g < kGuards; ++g)
          guarded_init(&guards[g],
                       [g] { inits[g].fetch_add(1); });
      });
    }
    for (auto &t : threads)
      t.join();
    for (int g = 0; g < kGuards; ++g)
      CHECK(inits[g].load() == 1);
  }

  // Abort and retry: the first initializer throws; a waiter
  // blocked in header must become the next initializer.
  {
    static int guard;
    static std::atomic<int> attempts;
    static std::atomic<bool> first_inside;
    std::thread first([] {
      try {
        guarded_init(&guard, [] {
          attempts.fetch_add(1);
          first_inside.store(true);
          std::this_thread::sleep_for(std::chrono::milliseconds(50));
          throw 7;
        });
        CHECK(false); // must have thrown
      } catch (int) {
      }
    });
    std::thread second([] {
      while (!first_inside.load())
        std::this_thread::yield();
      guarded_init(&guard, [] { attempts.fetch_add(1); });
    });
    first.join();
    second.join();
    CHECK(attempts.load() == 2);
    CHECK(!(guard > _Init_thread_epoch) || guard != 0);
    int inits = 0;
    CHECK(!guarded_init(&guard, [&] { ++inits; }));
    CHECK(inits == 0);
  }

  // Nested initialization of a different guard inside an
  // initializer, raced by another thread.
  {
    static int outer_guard, inner_guard;
    static std::atomic<int> outer_inits, inner_inits;
    auto run = [] {
      guarded_init(&outer_guard, [] {
        outer_inits.fetch_add(1);
        guarded_init(&inner_guard,
                     [] { inner_inits.fetch_add(1); });
      });
      guarded_init(&inner_guard,
                   [] { inner_inits.fetch_add(1); });
    };
    std::thread a(run), b(run);
    a.join();
    b.join();
    CHECK(outer_inits.load() == 1);
    CHECK(inner_inits.load() == 1);
  }

  // Fresh thread after completion: slow-paths once, header
  // returns without initializing, epoch then covers the guard.
  {
    static int guard;
    guarded_init(&guard, [] {});
    std::thread t([] {
      int inits = 0;
      CHECK(guard > _Init_thread_epoch);
      CHECK(!guarded_init(&guard, [&] { ++inits; }));
      CHECK(inits == 0);
      CHECK(!(guard > _Init_thread_epoch));
    });
    t.join();
  }

  if (failures == 0)
    std::printf("msvc-init-thread host test: pass\n");
  return failures ? 1 : 0;
}
