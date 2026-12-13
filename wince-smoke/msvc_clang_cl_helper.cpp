//===-- msvc_clang_cl_helper.cpp - clang-cl WinCE link smoke ----*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Helper half of the clang-cl + armv5te-unknown-wince-msvc link
// smoke; see msvc_clang_cl_entry.cpp.
//
//===----------------------------------------------------------------------===//

struct ClSample {
  int base;
  int add(int x);
};

int ClSample::add(int x) { return base + x; }
