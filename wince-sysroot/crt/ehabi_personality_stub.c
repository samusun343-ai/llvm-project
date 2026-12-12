//===-- ehabi_personality_stub.c - temporary EHABI personality ----*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// STUB ONLY -- NOT a real exception runtime.
//
// Synchronous EHABI unwind tables are the WinCE default, so objects
// from crt/, libc-min/, hello.c and the compiler-rt builtins carry
// .exidx entries that can reference the compact-model personality
// routines __aeabi_unwind_cpp_pr0/1/2. Their real provider is
// libunwind's EHABI path (Phase 1d-4), which does not exist yet;
// without these definitions the hello link cannot close.
//
// This file is deliberately NOT part of libwince-crt.a: build-hello.sh
// links it explicitly, and it must be dropped from the link line as
// soon as libunwind provides the real personalities (keeping both
// would either duplicate the symbols or silently shadow the real
// unwinder). If an exception ever tries to unwind through a frame
// while this stub is linked, abort() is the honest outcome: there is
// no unwinder to do anything else.
//
//===----------------------------------------------------------------------===//

#include <stdlib.h>

void __aeabi_unwind_cpp_pr0(void) { abort(); }
void __aeabi_unwind_cpp_pr1(void) { abort(); }
void __aeabi_unwind_cpp_pr2(void) { abort(); }
