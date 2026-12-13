//===-- msvc_eh_sysroot.cpp - exceptions via sysroot defaults -*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Stage E1 of design/msvc-eh-rtti.md.  Linked by the CI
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
  int ok = caught == 43 && guard_dtors == 1;
  printf("msvc-eh-sysroot: caught=%d guard_dtors=%d pass=%d\n", caught,
         guard_dtors, ok ? 1 : 0);
  return ok ? 0 : 1;
}
