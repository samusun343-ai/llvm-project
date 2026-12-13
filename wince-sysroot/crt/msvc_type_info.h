//===-- msvc_type_info.h - type_info for the WinCE MSVC ABI ----*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Minimal declaration of ::type_info for the Microsoft C++ ABI
// flavour of WinCE (--target=armv5te-unknown-wince-msvc), for
// code that uses typeid/dynamic_cast without a C++ standard
// library header.  The layout is the Microsoft TypeDescriptor
// layout the compiler emits for ??_R0 objects: vftable pointer,
// a spare pointer (the runtime caches the undecorated name
// there), then the decorated name as a trailing char array.
// The implementation is in msvc_type_info.cpp, part of
// libwince-msvc-rt.a; it is self-contained and is not imported
// from the device (coredll exports a type_info vftable, but
// binding every TU to that ordinal import would break the
// self-contained sysroot, and the decorated-name comparison in
// the runtime makes the two implementations agree anyway).
//
// Do not include this together with libc++ <typeinfo>: that
// header declares an Itanium-ABI std::type_info for the default
// WinCE triple.  A Microsoft-ABI libc++ sysroot is a separate
// stage (design/msvc-eh-rtti.md section 3.2); until then this
// header is the type_info declaration for the msvc flavour.
//
//===----------------------------------------------------------------------===//

#ifndef WINCE_MSVC_TYPE_INFO_H
#define WINCE_MSVC_TYPE_INFO_H

class type_info {
public:
  virtual ~type_info();

  // Undecorated name for the common shapes (class/struct/union,
  // fundamental types, one level of pointer); the decorated name
  // is returned for anything else.  See msvc_type_info.cpp.
  const char *name() const;
  // The decorated name exactly as stored in the TypeDescriptor.
  const char *raw_name() const;
  bool before(const type_info &rhs) const;
  __SIZE_TYPE__ hash_code() const;
  bool operator==(const type_info &rhs) const;
  bool operator!=(const type_info &rhs) const;

private:
  type_info();
  type_info(const type_info &);
  type_info &operator=(const type_info &);
  int __compare(const type_info &rhs) const;

  void *__spare; // undecorated-name cache, written by name()
  char __decorated[1];
};

namespace std {
using ::type_info;
} // namespace std

#endif // WINCE_MSVC_TYPE_INFO_H
