//===-- msvc_rtti_sysroot.cpp - RTTI via sysroot driver defaults -*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Linked by the CI sysroot step with driver defaults only:
//   clang++ --target=armv5te-unknown-wince-msvc --sysroot=<sysroot>
// so crt, libc and libwince-msvc-rt.a (instead of the Itanium
// libc++/libc++abi) must close the link, and the packaged
// <wince/msvc_type_info.h> must be the type_info declaration.
// Prints "msvc-rtti-sysroot: pass=1" and returns 0 on success
// when run on device/QEMU.
//
//===----------------------------------------------------------------------===//

#include <stdio.h>
#include <wince/msvc_type_info.h>

struct Base {
  virtual ~Base();
  int b;
};
Base::~Base() {}

struct Derived : Base {
  int d;
};

int main() {
  Derived derived;
  Base *base = &derived;
  int ok = (typeid(*base) == typeid(Derived)) &&
           dynamic_cast<void *>(base) == static_cast<void *>(&derived) &&
           dynamic_cast<Derived *>(base) == &derived;
  printf("msvc-rtti-sysroot: type=%s pass=%d\n", typeid(*base).name(),
         ok ? 1 : 0);
  return ok ? 0 : 1;
}
