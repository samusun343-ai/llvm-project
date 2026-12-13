//===-- msvc_terminate.cpp - terminate for the WinCE MSVC ABI ---*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Minimal std::terminate for the Microsoft C++ ABI flavour of
// WinCE, under both names the compiler can reference
// (?terminate@@YAXXZ, and __std_terminate with an MSVC 2015+
// compatibility version).  There is no set_terminate handler
// registry yet (that is stage E3 of design/msvc-eh-rtti.md);
// terminate() aborts.  This TU is separate in
// libwince-msvc-rt.a so a program that provides its own
// terminate does not get a duplicate definition: the archive
// member is only pulled when terminate is otherwise undefined.
//
//===----------------------------------------------------------------------===//

extern "C" void abort();

void terminate() { abort(); }

extern "C" void __std_terminate() { abort(); }
