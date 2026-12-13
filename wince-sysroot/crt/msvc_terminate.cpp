//===-- msvc_terminate.cpp - handler registries (WinCE MSVC) --*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// std::terminate / std::unexpected / std::set_new_handler and
// their handler registries for the Microsoft C++ ABI flavour
// of WinCE, stage E3 of design/msvc-eh-rtti.md.  terminate is
// provided under every name the compiler or user code can
// reference: ?terminate@std@@YAXXZ (std::terminate),
// ?terminate@@YAXXZ (the global name clang emits for noexcept
// violations and uncaught exceptions at the default MSVC
// compatibility version) and __std_terminate (MSVC 2015+
// compatibility version); unexpected likewise.  This TU is
// separate in libwince-msvc-rt.a so a program that provides
// its own terminate does not get a duplicate definition: the
// archive member is only pulled when one of these names is
// otherwise undefined.
//
// Semantics: handlers are process-wide (per image, with the
// statically linked runtime; a DLL and its exe each have their
// own registry, the documented DLL deviation).  A null handler
// installed with set_terminate/set_unexpected restores the
// default and get_terminate/get_unexpected return null in that
// state.  terminate calls the installed handler, or aborts
// when none is installed; a handler that returns, throws, or
// calls terminate again ends in abort.  unexpected calls the
// installed handler and then terminate when it returns; with
// no handler it calls terminate directly.  There is no
// exception-specification filtering behind unexpected (the
// frontend generates no filters for this flavour, design
// section 4.4): a handler that throws lets that exception
// propagate to unexpected's caller.  Registry accesses are
// plain pointer loads/stores, unsynchronized, matching the
// CE-generation runtime this flavour models.
//
//===----------------------------------------------------------------------===//

#include "msvc_exception.h"

extern "C" [[noreturn]] void abort();

namespace {

std::terminate_handler terminate_handler_slot;
std::unexpected_handler unexpected_handler_slot;
std::new_handler new_handler_slot;
bool terminating;

} // namespace

namespace std {

[[noreturn]] void terminate() noexcept {
  if (terminating)
    abort();
  terminating = true;
  if (terminate_handler_slot)
    terminate_handler_slot();
  abort();
}

terminate_handler set_terminate(terminate_handler handler) noexcept {
  terminate_handler previous = terminate_handler_slot;
  terminate_handler_slot = handler;
  // Installing a handler also clears the reentrancy latch, so
  // a handler that transferred control out without returning
  // (longjmp, as tests do; the standard leaves that
  // unspecified) does not poison later terminate calls.
  terminating = false;
  return previous;
}

terminate_handler get_terminate() noexcept { return terminate_handler_slot; }

[[noreturn]] void unexpected() {
  if (unexpected_handler_slot)
    unexpected_handler_slot();
  terminate();
}

unexpected_handler set_unexpected(unexpected_handler handler) noexcept {
  unexpected_handler previous = unexpected_handler_slot;
  unexpected_handler_slot = handler;
  return previous;
}

unexpected_handler get_unexpected() noexcept {
  return unexpected_handler_slot;
}

new_handler set_new_handler(new_handler handler) noexcept {
  new_handler previous = new_handler_slot;
  new_handler_slot = handler;
  return previous;
}

new_handler get_new_handler() noexcept { return new_handler_slot; }

} // namespace std

// Global-scope names clang emits (see the file header), plus
// the MSVC 2015+ spellings.
[[noreturn]] void terminate() { std::terminate(); }
[[noreturn]] void unexpected() { std::unexpected(); }
extern "C" [[noreturn]] void __std_terminate() { std::terminate(); }
extern "C" [[noreturn]] void __std_unexpected() { std::unexpected(); }

// Current new handler for operator new (msvc_new_delete.cpp),
// which retries allocation while a handler is installed.
extern "C" std::new_handler __wince_msvc_new_handler() {
  return new_handler_slot;
}

// The extern "C" spellings libc++'s Microsoft-ABI exception
// support expects (exception_msvc.ipp upstream).  This
// flavour's libc++ is built to use the std:: definitions
// above directly, but providing the C names too keeps the
// registry singular for any other consumer instead of
// splitting it across two implementations.
extern "C" std::terminate_handler
set_terminate(std::terminate_handler handler) noexcept {
  return std::set_terminate(handler);
}
extern "C" std::terminate_handler _get_terminate() noexcept {
  return std::get_terminate();
}
extern "C" std::unexpected_handler
set_unexpected(std::unexpected_handler handler) noexcept {
  return std::set_unexpected(handler);
}
extern "C" std::unexpected_handler _get_unexpected() noexcept {
  return std::get_unexpected();
}
