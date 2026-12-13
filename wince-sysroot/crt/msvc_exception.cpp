//===-- msvc_exception.cpp - std::exception (WinCE MSVC ABI) --*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Self-contained std::exception / bad_alloc / bad_cast /
// bad_typeid for the Microsoft C++ ABI flavour of WinCE, stage
// E3 of design/msvc-eh-rtti.md, plus the noreturn throw helpers
// the rest of the runtime uses instead of terminating:
//   __wince_msvc_throw_bad_alloc  operator new failure
//   __wince_msvc_throw_bad_cast   failed reference dynamic_cast
//   __wince_msvc_throw_bad_typeid typeid of a null pointer
//
// Unlike the other runtime TUs this one is compiled WITH
// exceptions: the throw helpers are ordinary throw expressions,
// so the compiler generates the ThrowInfo/CatchableTypeArray
// (including the std::exception base entry a catch by base
// needs) and the _CxxThrowException call.  Nothing here has a
// local object with a destructor, so the helpers need no
// landingpad of their own.  The class methods themselves never
// throw: message copies that fail to allocate leave what()
// returning the fallback string, and the derived default
// messages are static, so throwing bad_alloc while out of
// memory does not allocate.
//
//===----------------------------------------------------------------------===//

#include "msvc_exception.h"

extern "C" void *malloc(__SIZE_TYPE__);
extern "C" void free(void *);

namespace {

// Copy a message string; null on allocation failure.
const char *copy_message(const char *message) {
  __SIZE_TYPE__ length = __builtin_strlen(message) + 1;
  char *copy = static_cast<char *>(malloc(length));
  if (!copy)
    return nullptr;
  __builtin_memcpy(copy, message, length);
  return copy;
}

} // namespace

namespace std {

exception::exception() noexcept : _What(nullptr), _DoFree(false) {}

exception::exception(const char *message) noexcept
    : _What(message ? copy_message(message) : nullptr),
      _DoFree(_What != nullptr) {}

exception::exception(const char *message, int) noexcept
    : _What(message), _DoFree(false) {}

exception::exception(const exception &other) noexcept
    : _What(other._DoFree && other._What ? copy_message(other._What)
                                         : other._What),
      _DoFree(other._DoFree && _What != nullptr) {}

exception &exception::operator=(const exception &other) noexcept {
  if (this != &other) {
    const char *message =
        other._DoFree && other._What ? copy_message(other._What)
                                     : other._What;
    if (_DoFree)
      free(const_cast<char *>(_What));
    _What = message;
    _DoFree = other._DoFree && _What != nullptr;
  }
  return *this;
}

exception::~exception() noexcept {
  if (_DoFree)
    free(const_cast<char *>(_What));
}

const char *exception::what() const noexcept {
  return _What ? _What : "Unknown exception";
}

bad_alloc::bad_alloc() noexcept : exception("bad allocation", 1) {}
bad_alloc::bad_alloc(const char *message) noexcept : exception(message) {}
bad_alloc::bad_alloc(const char *message, int) noexcept
    : exception(message, 1) {}
bad_alloc::~bad_alloc() noexcept {}
const char *bad_alloc::what() const noexcept { return exception::what(); }

bad_array_new_length::bad_array_new_length() noexcept
    : bad_alloc("bad array new length", 1) {}
bad_array_new_length::bad_array_new_length(const char *message) noexcept
    : bad_alloc(message) {}
bad_array_new_length::~bad_array_new_length() noexcept {}
const char *bad_array_new_length::what() const noexcept {
  return exception::what();
}

bad_exception::bad_exception() noexcept : exception("bad exception", 1) {}
bad_exception::bad_exception(const char *message) noexcept
    : exception(message) {}
bad_exception::~bad_exception() noexcept {}
const char *bad_exception::what() const noexcept {
  return exception::what();
}

bad_cast::bad_cast() noexcept : exception("bad cast", 1) {}
bad_cast::bad_cast(const char *message) noexcept : exception(message) {}
bad_cast::~bad_cast() noexcept {}
const char *bad_cast::what() const noexcept { return exception::what(); }

bad_typeid::bad_typeid() noexcept : exception("bad typeid", 1) {}
bad_typeid::bad_typeid(const char *message) noexcept : exception(message) {}
bad_typeid::~bad_typeid() noexcept {}
const char *bad_typeid::what() const noexcept { return exception::what(); }

} // namespace std

extern "C" [[noreturn]] void __wince_msvc_throw_bad_alloc() {
  throw std::bad_alloc();
}

extern "C" [[noreturn]] void __wince_msvc_throw_bad_cast() {
  throw std::bad_cast();
}

extern "C" [[noreturn]] void __wince_msvc_throw_bad_typeid() {
  throw std::bad_typeid();
}
