//===-- msvc_clang_cl_entry.cpp - clang-cl WinCE link smoke -----*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Entry point for the clang-cl + armv5te-unknown-wince-msvc link
// smoke (build-msvc-clang-cl.sh).  ClSample::add is defined in
// msvc_clang_cl_helper.cpp, archived as clhelper.lib, and pulled
// in through /link /LIBPATH: + /DEFAULTLIB: so the link only
// succeeds if the Microsoft-mangled name (?add@ClSample@@QAAHH@Z)
// matches across the two clang-cl compilations and the /link
// translation works.
//
//===----------------------------------------------------------------------===//

struct ClSample {
  int base;
  int add(int x);
};

extern "C" int cl_entry() {
  ClSample s;
  s.base = 40;
  return s.add(2);
}
