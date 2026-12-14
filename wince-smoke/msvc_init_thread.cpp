//===-- msvc_init_thread.cpp - magic statics smoke -------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Stage E4 of design/msvc-eh-rtti.md: thread-safe
// function-local statics for --target=armv5te-unknown-wince-msvc.
// Threadsafe statics default on in the driver, so each
// dynamically initialized function-local static below must be
// guarded by the Microsoft-ABI protocol
// (_Init_thread_header/footer/abort + _Init_thread_epoch,
// runtime in wince-sysroot/crt/msvc_init_thread.cpp), not by
// the Itanium __cxa_guard_* contract and not by the
// unguarded bit test -fno-threadsafe-statics emits.
//
// build-msvc-init-thread.sh compiles this -nostdlib, checks
// the guard symbols and IR shape, links against
// libwince-msvc-rt.a plus stubs, and host-runs the protocol
// logic with real competing threads
// (msvc_init_thread_host_test.cpp).  The multi-threaded
// on-device check is msvc_init_thread_sysroot.cpp (QEMU).
//
//===----------------------------------------------------------------------===//

struct Counter {
  int value;
  Counter() : value(41) { ++constructions; }
  static int constructions;
};
int Counter::constructions;

__attribute__((noinline)) Counter &counter() {
  static Counter instance;
  return instance;
}

// A second static in the same function gets its own guard
// under the thread-safe protocol (per-variable guards, not
// the shared bitmask of the non-thread-safe form).
__attribute__((noinline)) int &second_value() {
  static int first = 1;
  static int second = first + 1;
  return second;
}

// An initializer that throws must run _Init_thread_abort so
// the next access retries instead of observing a half-built
// object or deadlocking on the -1 guard.
static int attempts;
struct Flaky {
  int value;
  Flaky() : value(7) {
    if (++attempts == 1)
      throw 3;
  }
};

__attribute__((noinline)) Flaky &flaky() {
  static Flaky instance;
  return instance;
}

// Nested magic statics: initializing the outer runs the full
// protocol for the inner.
__attribute__((noinline)) int &inner_value() {
  static int value = 5;
  return value;
}
__attribute__((noinline)) int &outer_value() {
  static int value = inner_value() + 1;
  return value;
}

// Trivially initialized statics need no guard at all; this
// one must not pull the runtime in by itself.
__attribute__((noinline)) int &trivial_value() {
  static int value = 9;
  return value;
}

// Referenced so LLD defines them; check_ehabi.py verifies
// they bound the .exidx section.  libunwind does this in a
// sysroot link; this -nostdlib link has no libunwind, and an
// unreferenced synthetic symbol does not reach the COFF
// symbol table (same pattern as msvc_eh.cpp).
extern "C" char __exidx_start;
extern "C" char __exidx_end;

extern "C" int init_thread_entry() {
  int ok = 1;
  ok &= &__exidx_start < &__exidx_end;
  ok &= counter().value == 41;
  ok &= counter().value == 41;
  ok &= Counter::constructions == 1;
  ok &= second_value() == 2;
  try {
    (void)flaky();
    ok = 0; // first attempt must throw
  } catch (int e) {
    ok &= e == 3;
  }
  ok &= flaky().value == 7; // retry after abort succeeds
  ok &= attempts == 2;
  ok &= outer_value() == 6;
  ok &= trivial_value() == 9;
  return ok ? 0 : 1;
}
