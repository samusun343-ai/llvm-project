//===-- msvc_new_delete.cpp - operator new/delete (WinCE MSVC) -*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Unsized operator new/delete (scalar and array) for the
// Microsoft C++ ABI flavour of WinCE, on top of malloc/free.
// These are needed for link closure even without exceptions:
// every scalar deleting destructor (??_G...@@UAAPAXI@Z, the
// vftable slot) references operator delete.  The driver defaults
// sized/aligned deallocation off for this flavour, matching the
// CE-generation runtime surface, so no sized forms are provided.
//
// Allocation failure must throw bad_alloc; the exception runtime
// does not exist yet, so operator new terminates on failure
// instead of returning null (stage E3 of design/msvc-eh-rtti.md
// replaces that with a throw).  The nothrow forms return null.
//
// Separate TU in libwince-msvc-rt.a: a program that defines its
// own operator new/delete does not pull this member.
//
//===----------------------------------------------------------------------===//

void terminate();

extern "C" void *malloc(__SIZE_TYPE__);
extern "C" void free(void *);

namespace std {
struct nothrow_t {
  explicit nothrow_t(int) {}
};
} // namespace std

void *operator new(__SIZE_TYPE__ size) {
  void *p = malloc(size ? size : 1);
  if (!p)
    terminate(); // bad_alloc once exceptions land (stage E3)
  return p;
}

void *operator new[](__SIZE_TYPE__ size) { return operator new(size); }

void *operator new(__SIZE_TYPE__ size, const std::nothrow_t &) {
  return malloc(size ? size : 1);
}

void *operator new[](__SIZE_TYPE__ size, const std::nothrow_t &) {
  return malloc(size ? size : 1);
}

void operator delete(void *p) { free(p); }

void operator delete[](void *p) { free(p); }

void operator delete(void *p, const std::nothrow_t &) { free(p); }

void operator delete[](void *p, const std::nothrow_t &) { free(p); }
