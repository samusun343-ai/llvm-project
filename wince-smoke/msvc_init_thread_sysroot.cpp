//===-- msvc_init_thread_sysroot.cpp - magic statics, sysroot --*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Stage E4 of design/msvc-eh-rtti.md.  Linked by the CI
// sysroot step with driver defaults only:
//   clang++ --target=armv5te-unknown-wince-msvc --sysroot=<sysroot>
// so crt, libc, libwince-msvc-rt.a (the _Init_thread_*
// runtime), libunwind and compiler-rt builtins (emutls) must
// close the link with threadsafe statics defaulted on.
// Prints "msvc-init-thread-sysroot: ... pass=1" and returns 0
// on success when run on device/QEMU (CI links and inspects
// the PE; QEMU measurement is the parent's pass).
//
// What is exercised:
//   * 8 threads racing one magic static whose constructor is
//     slow: exactly one construction, every thread observes
//     the fully constructed value
//   * 16 further magic statics raced by the same threads:
//     each constructed exactly once
//   * an initializer that throws on first attempt: the
//     _Init_thread_abort path lets the next access retry and
//     succeed (attempts == 2)
//   * nested magic statics (outer initializer touches inner)
//   * a fresh thread after completion observes the value
//     without reconstructing
//
//===----------------------------------------------------------------------===//

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <thread>
#include <vector>

namespace {

std::atomic<int> raced_constructions;
struct Raced {
  int value;
  Raced() : value(1234) {
    // Widen the race window so contenders really block in
    // _Init_thread_header instead of arriving after footer.
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    raced_constructions.fetch_add(1);
  }
};

Raced &raced() {
  static Raced instance;
  return instance;
}

const int kMany = 16;
std::atomic<int> many_constructions[kMany];

template <std::size_t N> int &many_value() {
  static int value = [] {
    many_constructions[N].fetch_add(1);
    return N + 100;
  }();
  return value;
}

template <std::size_t... Ns> bool check_many(std::index_sequence<Ns...>) {
  bool ok = true;
  ((ok &= many_value<Ns>() == Ns + 100), ...);
  return ok;
}

std::atomic<int> flaky_attempts;
struct Flaky {
  int value;
  Flaky() : value(7) {
    if (flaky_attempts.fetch_add(1) == 0)
      throw 3;
  }
};

Flaky &flaky() {
  static Flaky instance;
  return instance;
}

int &inner_value() {
  static int value = 5;
  return value;
}
int &outer_value() {
  static int value = inner_value() + 1;
  return value;
}

} // namespace

int main() {
  std::atomic<int> observed_ok;
  observed_ok.store(0);
  {
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
      threads.emplace_back([&] {
        bool ok = raced().value == 1234;
        ok &= check_many(std::make_index_sequence<kMany>{});
        if (ok)
          observed_ok.fetch_add(1);
      });
    }
    for (auto &t : threads)
      t.join();
  }

  int many_once = 1;
  for (int i = 0; i < kMany; ++i)
    many_once &= many_constructions[i].load() == 1;

  int flaky_ok = 0;
  try {
    (void)flaky();
  } catch (int e) {
    flaky_ok = e == 3;
  }
  flaky_ok &= flaky().value == 7;
  flaky_ok &= flaky_attempts.load() == 2;

  int nested_ok = outer_value() == 6;

  // Fresh thread after completion: no reconstruction.
  int fresh_ok = 0;
  std::thread fresh([&] {
    fresh_ok = raced().value == 1234 &&
               raced_constructions.load() == 1;
  });
  fresh.join();

  int ok = raced_constructions.load() == 1 &&
           observed_ok.load() == 8 && many_once && flaky_ok &&
           nested_ok && fresh_ok;
  std::printf("msvc-init-thread-sysroot: raced=%d observed=%d "
              "many_once=%d flaky=%d nested=%d fresh=%d pass=%d\n",
              raced_constructions.load(), observed_ok.load(),
              many_once, flaky_ok, nested_ok, fresh_ok,
              ok ? 1 : 0);
  return ok ? 0 : 1;
}
