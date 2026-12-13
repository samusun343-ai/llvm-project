//===-- msvc_purecall.cpp - _purecall for the WinCE MSVC ABI ----*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// _purecall for the Microsoft C++ ABI flavour of WinCE: the
// vftable slot of an abstract class points here, so any
// polymorphic abstract base needs it at link time even though
// calling a pure virtual function is undefined behaviour.
// Terminate instead of returning.  Separate TU in
// libwince-msvc-rt.a, pulled only when referenced.
//
//===----------------------------------------------------------------------===//

void terminate();

extern "C" int _purecall() {
  terminate();
  return 0;
}
