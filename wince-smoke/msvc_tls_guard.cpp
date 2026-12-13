//===-- msvc_tls_guard.cpp - dynamic TLS guard codegen check --*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Compile-only check (CI greps the IR): a dynamically
// initialized thread_local with a destructor must emit the
// __tls_guard check + __dyn_tls_on_demand_init call on every
// access in the WinCE Microsoft-ABI flavour, including from
// the non-clang-cl entry point, which carries no MSVC
// compatibility version.  WinCE has no loader TLS callbacks,
// so without the guard the .CRT$XDU initializers never run
// and neither the constructor nor __tlregdtor registration
// happens in any thread (QEMU: pthread-run-msvc
// tls_destructed=0, fail_mask=0x8).
//
//===----------------------------------------------------------------------===//

struct Probe {
  int value;
  Probe() : value(-1) {}
  ~Probe() {}
};

static thread_local Probe probe;

int msvc_tls_guard_get() { return probe.value; }
void msvc_tls_guard_set(int value) { probe.value = value; }
