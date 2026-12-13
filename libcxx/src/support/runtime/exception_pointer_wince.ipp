// -*- C++ -*-
//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

// std::exception_ptr / std::nested_exception for the WinCE
// Microsoft C++ ABI flavour.  The upstream Microsoft-ABI
// implementation (exception_pointer_msvc.ipp) is built on SEH
// (windows.h/eh.h, RaiseException, __current_exception), none
// of which exists on WinCE: exceptions in this flavour use
// the Microsoft type system transported over ARM EHABI
// landingpads by libwince-msvc-rt.a.  That runtime owns the
// exception object and its lifetime, so this file is only the
// libc++-side shell over its reference-counted handle:
//
//   __wince_msvc_current_exception()      -> handle or null
//   __wince_msvc_exception_ptr_addref(h)
//   __wince_msvc_exception_ptr_release(h)
//   __wince_msvc_rethrow_exception(h)     -> noreturn
//
// The opaque pointer an exception_ptr carries is the runtime
// handle itself; copying an exception_ptr is one addref and
// destroying it is one release.  The exception object is
// destroyed by the runtime when the last handler and the
// last exception_ptr reference are both gone.

#ifndef _LIBCPP_ABI_MICROSOFT
#  error this header can only be used when targeting the MSVC ABI
#endif
#ifndef __WINCE__
#  error this header can only be used when targeting WinCE
#endif

#include <__verbose_abort>
#include <exception>

extern "C" {
void* __wince_msvc_make_exception_ptr(void* __object, const void* __throw_info);
void* __wince_msvc_current_exception() noexcept;
void __wince_msvc_exception_ptr_addref(void* __handle) noexcept;
void __wince_msvc_exception_ptr_release(void* __handle) noexcept;
[[noreturn]] void __wince_msvc_rethrow_exception(void* __handle);
} // extern "C"

_LIBCPP_BEGIN_UNVERSIONED_NAMESPACE_STD

exception_ptr::exception_ptr(const exception_ptr& __other) noexcept : __ptr_(__other.__ptr_) {
  __wince_msvc_exception_ptr_addref(__ptr_);
}

exception_ptr& exception_ptr::operator=(const exception_ptr& __other) noexcept {
  if (__ptr_ != __other.__ptr_) {
    __wince_msvc_exception_ptr_addref(__other.__ptr_);
    __wince_msvc_exception_ptr_release(__ptr_);
    __ptr_ = __other.__ptr_;
  }
  return *this;
}

exception_ptr::~exception_ptr() noexcept { __wince_msvc_exception_ptr_release(__ptr_); }

exception_ptr exception_ptr::__from_native_exception_pointer(void* __p) noexcept {
  exception_ptr __result;
  __result.__ptr_ = __p;
  return __result;
}

exception_ptr __copy_exception_ptr(void* __except, const void* __ptr) {
  // make_exception_ptr's Microsoft-ABI path: __except points
  // at the exception object and __ptr at its ThrowInfo (from
  // the __GetExceptionInfo builtin in the caller's TU).  The
  // runtime heap-copies the object into a fresh handle.
  if (!__ptr)
    return exception_ptr();
  return exception_ptr::__from_native_exception_pointer(__wince_msvc_make_exception_ptr(__except, __ptr));
}

exception_ptr current_exception() noexcept {
  return exception_ptr::__from_native_exception_pointer(__wince_msvc_current_exception());
}

[[noreturn]] void rethrow_exception(exception_ptr __p) {
  if (!__p)
    _LIBCPP_VERBOSE_ABORT("rethrow_exception was called with a null exception_ptr");
  __wince_msvc_rethrow_exception(__p.__ptr_);
}

nested_exception::nested_exception() noexcept : __ptr_(current_exception()) {}

nested_exception::~nested_exception() noexcept {}

[[noreturn]] void nested_exception::rethrow_nested() const {
  if (!__ptr_)
    _LIBCPP_VERBOSE_ABORT("rethrow_nested was called with no nested exception");
  rethrow_exception(__ptr_);
}

_LIBCPP_END_UNVERSIONED_NAMESPACE_STD
