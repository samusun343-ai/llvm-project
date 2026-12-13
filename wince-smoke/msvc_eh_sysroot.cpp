//===-- msvc_eh_sysroot.cpp - exceptions via sysroot defaults -*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Stages E1-E3 of design/msvc-eh-rtti.md.  Linked by the CI
// sysroot step with driver defaults only:
//   clang++ --target=armv5te-unknown-wince-msvc --sysroot=<sysroot>
// so crt, libc, libwince-msvc-rt.a (personality + throw/catch
// runtime), libunwind and compiler-rt builtins (emutls) must
// close the link with exceptions defaulted on.  Prints
// "msvc-eh-sysroot: pass=1" and returns 0 on success when run
// on device/QEMU (QEMU measurement is deferred; CI links and
// inspects the PE).
//
//===----------------------------------------------------------------------===//

#include <stdio.h>
#include <string.h>

#include <wince/msvc_exception.h>
#include <wince/msvc_type_info.h>

struct Error {
  int code;
  explicit Error(int c) : code(c) {}
};

static int guard_dtors;
struct Guard {
  ~Guard() { ++guard_dtors; }
};

__attribute__((noinline)) static void throw_error() {
  Guard guard;
  throw Error(42);
}

struct CastBase {
  virtual ~CastBase() {}
};
struct CastDerived : CastBase {};
struct CastOther : CastBase {};

int main() {
  int caught = 0;
  try {
    try {
      throw_error();
    } catch (const Error &e) {
      caught = e.code;
      throw; // rethrow to the outer handler
    }
  } catch (...) {
    caught += 1;
  }
  // E3: bad_alloc from operator new, bad_cast from a failed
  // reference dynamic_cast, both caught by std::exception&,
  // and the handler registries link and round-trip.
  int e3 = 0;
  try {
    char *p = new char[static_cast<__SIZE_TYPE__>(1) << 30];
    (void)p;
  } catch (const std::bad_alloc &e) {
    if (strcmp(e.what(), "bad allocation") == 0)
      ++e3;
  }
  CastOther other;
  CastBase *base = &other;
  try {
    CastDerived &derived = dynamic_cast<CastDerived &>(*base);
    (void)derived;
  } catch (const std::exception &e) {
    if (strcmp(e.what(), "bad cast") == 0)
      ++e3;
  }
  std::terminate_handler old_terminate = std::set_terminate(nullptr);
  if (std::get_terminate() == nullptr)
    ++e3;
  std::set_terminate(old_terminate);
  int ok = caught == 43 && guard_dtors == 1 && e3 == 3;
  printf("msvc-eh-sysroot: caught=%d guard_dtors=%d e3=%d pass=%d\n",
         caught, guard_dtors, e3, ok ? 1 : 0);
  return ok ? 0 : 1;
}
