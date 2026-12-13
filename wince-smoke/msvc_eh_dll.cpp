//===-- msvc_eh_dll.cpp - DLL side of the EH crossing check --*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Stage E2 of design/msvc-eh-rtti.md: exceptions crossing a DLL
// boundary between images built with this toolchain.  This DLL
// throws; msvc_eh_dll_exe.cpp catches.  Type matching is by
// TypeDescriptor decorated name, so the DllError/DllBase types
// defined independently in both images match even though each
// image statically links its own libwince-msvc-rt.a copy (the
// per-image handled-exception stack and uncaught count that
// implies are the documented DLL deviation of the design;
// unwind itself crosses via the exe-hosted unwind hub in a
// sysroot link, and via .exidx in each image here).
//
// Linked -nostdlib by build-msvc-eh.sh with msvc_eh_stubs.cpp;
// CI links and inspects the PE, running it is part of the
// deferred QEMU pass.
//
//===----------------------------------------------------------------------===//

struct DllBase {
  int code;
  virtual ~DllBase() {}
};
struct DllError : DllBase {
  explicit DllError(int c) { code = c; }
};

static int guard_dtors;
struct DllGuard {
  ~DllGuard() { ++guard_dtors; }
};

extern "C" __declspec(dllexport) void wince_msvc_eh_dll_throw_error() {
  DllGuard guard;
  throw DllError(77);
}

extern "C" __declspec(dllexport) void wince_msvc_eh_dll_throw_int() {
  throw 55;
}

extern "C" __declspec(dllexport) int wince_msvc_eh_dll_guard_dtors() {
  return guard_dtors;
}

// Referenced so LLD defines them; check_ehabi.py verifies they
// bound the .exidx section of the DLL as well.
extern "C" char __exidx_start;
extern "C" char __exidx_end;

// Minimal entry for the -nostdlib link; a sysroot DLL gets
// DllMainCRTStartup from libwince-crt.a instead.
extern "C" int DllMainCRTStartup(void *, unsigned, void *) {
  return &__exidx_start < &__exidx_end ? 1 : 0;
}
