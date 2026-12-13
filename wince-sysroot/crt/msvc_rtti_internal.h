//===-- msvc_rtti_internal.h - MS RTTI table layout -------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Layout of the Microsoft-ABI RTTI tables clang emits for the
// WinCE MSVC flavour (32-bit, absolute pointers, no image-relative
// fields and no CompleteObjectLocator self pointer), shared by
// the runtime pieces in libwince-msvc-rt.a
// (design/msvc-eh-rtti.md section 3).  These tables are only
// guaranteed self-consistent within a process built with this
// toolchain: the device exports no ??_R descriptors, so
// dynamic_cast/typeid on device-side objects is unsupported.
//
//===----------------------------------------------------------------------===//

#ifndef WINCE_MSVC_RTTI_INTERNAL_H
#define WINCE_MSVC_RTTI_INTERNAL_H

// std::terminate under its Microsoft-ABI name (?terminate@@YAXXZ).
// Declared at global scope because that is how the name mangles;
// defined in msvc_terminate.cpp unless the program provides its
// own.
void terminate();

// Noreturn throw helpers defined in msvc_exception.cpp (stage
// E3): a failed reference dynamic_cast throws std::bad_cast and
// typeid of a null pointer throws std::bad_typeid, instead of
// the terminate the RTTI stages used before the exception
// runtime existed.
extern "C" [[noreturn]] void __wince_msvc_throw_bad_cast();
extern "C" [[noreturn]] void __wince_msvc_throw_bad_typeid();
extern "C" [[noreturn]] void __wince_msvc_throw_bad_alloc();

namespace wince_msvc_rtti {

struct TypeDescriptor {
  const void *vfptr; // ??_7type_info@@6B@
  void *spare;       // undecorated-name cache
  char decorated[1]; // e.g. ".?AVFoo@ns@@"
};

struct ClassHierarchyDescriptor;

struct CompleteObjectLocator {
  int signature; // 0 for the 32-bit absolute-pointer form
  int offsetToTop;
  int vfPtrOffset; // constructor-displacement offset, usually 0
  const TypeDescriptor *typeDescriptor;
  const ClassHierarchyDescriptor *hierarchy;
};

struct BaseClassDescriptor {
  const TypeDescriptor *typeDescriptor;
  int numContainedBases;
  int mdisp; // offset within the (virtual) base subobject
  int pdisp; // vbptr offset in the complete object, -1 if none
  int vdisp; // byte offset of the vbtable entry
  int attributes;
  const ClassHierarchyDescriptor *hierarchy;
};

struct ClassHierarchyDescriptor {
  int reserved;
  int attributes;
  int numBaseClasses;
  const BaseClassDescriptor *const *baseClassArray;
};

// BaseClassDescriptor attribute bits, as emitted by
// MicrosoftCXXABI (MSRTTIClass flags).
enum {
  BCD_PRIVATE_ON_PATH = 0x01 | 0x08,
  BCD_AMBIGUOUS = 0x02,
  BCD_PRIVATE = 0x04,
  BCD_VIRTUAL = 0x10,
  BCD_HAS_HIERARCHY = 0x40
};

static inline const CompleteObjectLocator *locator_of(const void *object) {
  const void *const *vfptr =
      *static_cast<const void *const *const *>(object);
  return static_cast<const CompleteObjectLocator *>(vfptr[-1]);
}

// Address of the complete (most-derived) object, given a pointer
// to a polymorphic subobject that the compiler has already
// adjusted to carry a vfptr.
static inline const char *complete_object(const void *object,
                                   const CompleteObjectLocator *locator) {
  return static_cast<const char *>(object) - locator->offsetToTop;
}

static inline bool decorated_equal(const TypeDescriptor *a,
                            const TypeDescriptor *b) {
  if (a == b)
    return true;
  const char *x = a->decorated;
  const char *y = b->decorated;
  while (*x && *x == *y) {
    ++x;
    ++y;
  }
  return *x == *y;
}

} // namespace wince_msvc_rtti

#endif // WINCE_MSVC_RTTI_INTERNAL_H
