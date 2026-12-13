//===-- msvc_eh_dll_exe.cpp - exe side of the EH crossing check -*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Stage E2 of design/msvc-eh-rtti.md: catches exceptions thrown
// by msvc_eh_dll.cpp across the DLL boundary.  DllBase/DllError
// are defined here independently of the DLL's copies; matching
// is by TypeDescriptor decorated name, and catching the base
// exercises the CatchableType adjustment computed in the DLL
// against the handler in this image.  dll_eh_entry() returns 0
// when every check passes, otherwise a small failure code.
// Linked -nostdlib by build-msvc-eh.sh; running it is part of
// the deferred QEMU pass.
//
//===----------------------------------------------------------------------===//

struct DllBase {
  int code;
  virtual ~DllBase() {}
};
struct DllError : DllBase {
  explicit DllError(int c) { code = c; }
};

extern "C" __declspec(dllimport) void wince_msvc_eh_dll_throw_error();
extern "C" __declspec(dllimport) void wince_msvc_eh_dll_throw_int();
extern "C" __declspec(dllimport) int wince_msvc_eh_dll_guard_dtors();

extern "C" char __exidx_start;
extern "C" char __exidx_end;

extern "C" int dll_eh_entry() {
  if (!(&__exidx_start < &__exidx_end))
    return 1;
  try {
    wince_msvc_eh_dll_throw_error();
    return 2;
  } catch (const DllBase &base) {
    if (base.code != 77)
      return 3;
  } catch (...) {
    return 4;
  }
  // The DLL-side guard must have been destroyed while the
  // exception unwound out of the DLL.
  if (wince_msvc_eh_dll_guard_dtors() != 1)
    return 5;
  try {
    wince_msvc_eh_dll_throw_int();
    return 6;
  } catch (int v) {
    if (v != 55)
      return 7;
  }
  return 0;
}
