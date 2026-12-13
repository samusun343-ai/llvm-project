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
// Allocation failure follows the language rules (stage E3 of
// design/msvc-eh-rtti.md): while a new handler is installed
// (std::set_new_handler, registry in msvc_terminate.cpp) it is
// called and allocation is retried; a handler may free memory,
// throw, or terminate.  With no handler, or when the handler
// is cleared during the retry loop, operator new throws
// std::bad_alloc (__wince_msvc_throw_bad_alloc in
// msvc_exception.cpp; its default message is a static string,
// so the throw itself does not allocate -- though the
// exception-object heap copy in _CxxThrowException still needs
// a small allocation, and terminates if even that fails).  The
// nothrow forms return null and never call the handler.
//
// Separate TU in libwince-msvc-rt.a: a program that defines its
// own operator new/delete does not pull this member.
//
//===----------------------------------------------------------------------===//

#include "msvc_exception.h"

extern "C" void *malloc(__SIZE_TYPE__);
extern "C" void free(void *);

// Defined in msvc_exception.cpp / msvc_terminate.cpp.
extern "C" [[noreturn]] void __wince_msvc_throw_bad_alloc();
extern "C" void (*__wince_msvc_new_handler())();

namespace std {
const nothrow_t nothrow(0);
} // namespace std

void *operator new(__SIZE_TYPE__ size) {
  if (size == 0)
    size = 1;
  for (;;) {
    if (void *p = malloc(size))
      return p;
    void (*handler)() = __wince_msvc_new_handler();
    if (!handler)
      __wince_msvc_throw_bad_alloc();
    handler();
  }
}

void *operator new[](__SIZE_TYPE__ size) { return operator new(size); }

void *operator new(__SIZE_TYPE__ size, const std::nothrow_t &) noexcept {
  return malloc(size ? size : 1);
}

void *operator new[](__SIZE_TYPE__ size, const std::nothrow_t &) noexcept {
  return malloc(size ? size : 1);
}

void operator delete(void *p) noexcept { free(p); }

void operator delete[](void *p) noexcept { free(p); }

void operator delete(void *p, const std::nothrow_t &) noexcept {
  free(p);
}

void operator delete[](void *p, const std::nothrow_t &) noexcept {
  free(p);
}
