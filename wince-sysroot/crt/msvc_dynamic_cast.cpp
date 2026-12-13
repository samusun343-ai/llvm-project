//===-- msvc_dynamic_cast.cpp - __RTDynamicCast (WinCE MSVC ABI) -*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// dynamic_cast runtime for the Microsoft C++ ABI flavour of
// WinCE, stage R2 of design/msvc-eh-rtti.md.  The compiler
// passes a pointer already adjusted to a polymorphic subobject
// (vfDelta is the adjustment it applied, nonzero only when the
// source class has no vfptr of its own and the pointer was
// moved to a virtual base), the source and target
// TypeDescriptors, and whether the cast is to a reference.
//
// Semantics, following the language rules for dynamic_cast:
//   * the source subobject must be a public base of the
//     most-derived object (a private/protected path from the
//     most-derived class to the source subobject fails, even
//     when the target is the most-derived class itself);
//   * the target must occur as exactly one subobject of the
//     most-derived object (distinct addresses; a shared virtual
//     base occurring several times in the table is one
//     subobject) and that subobject must be public (at least
//     one public path to it).
// That covers downcasts, cross-casts between sibling bases and
// casts through virtual bases, and rejects ambiguous and
// private/protected targets.  Type identity is by decorated
// name, so descriptors from different modules match.
//
// A failed reference cast must throw bad_cast; the exception
// runtime does not exist yet, so it terminates instead (never a
// silent null return).  Stage E3 of the design replaces that
// with a throw.  dynamic_cast on device-side objects is
// unsupported: their vtables have no CompleteObjectLocator
// guarantee (the device exports no ??_R descriptors).
//
//===----------------------------------------------------------------------===//

#include "msvc_rtti_internal.h"

namespace {

using wince_msvc_rtti::BCD_PRIVATE_ON_PATH;
using wince_msvc_rtti::BaseClassDescriptor;
using wince_msvc_rtti::ClassHierarchyDescriptor;
using wince_msvc_rtti::CompleteObjectLocator;
using wince_msvc_rtti::TypeDescriptor;
using wince_msvc_rtti::complete_object;
using wince_msvc_rtti::decorated_equal;
using wince_msvc_rtti::locator_of;

// Address of the subobject a BaseClassDescriptor describes,
// within the complete object.  For a subobject inside a virtual
// base, PMD locates the vbptr in the complete object and the
// vbtable entry gives the virtual base offset from the vbptr;
// mdisp is then the offset within that virtual base.
const char *subobject_address(const char *complete,
                              const BaseClassDescriptor *base) {
  if (base->pdisp < 0)
    return complete + base->mdisp;
  const char *vbptr = complete + base->pdisp;
  const char *vbtable = *reinterpret_cast<const char *const *>(vbptr);
  int vbase_offset =
      *reinterpret_cast<const int *>(vbtable + base->vdisp);
  return vbptr + vbase_offset + base->mdisp;
}

} // namespace

extern "C" void *__RTDynamicCast(void *inptr, int vf_delta,
                                 void *src_type, void *target_type,
                                 int is_reference) {
  if (!inptr) {
    if (is_reference)
      terminate(); // bad_cast once exceptions land (stage E3)
    return nullptr;
  }

  const CompleteObjectLocator *locator = locator_of(inptr);
  const char *complete = complete_object(inptr, locator);
  const ClassHierarchyDescriptor *hierarchy = locator->hierarchy;
  const TypeDescriptor *src = static_cast<const TypeDescriptor *>(src_type);
  const TypeDescriptor *target =
      static_cast<const TypeDescriptor *>(target_type);
  const char *src_address = static_cast<const char *>(inptr) - vf_delta;

  // Locate the source subobject: same type at the same address.
  // It must be reachable from the most-derived class through a
  // public path (a shared virtual base may appear on both a
  // private and a public path; one public path is enough).
  bool src_found = false;
  bool src_public = false;
  for (int i = 0; i < hierarchy->numBaseClasses; ++i) {
    const BaseClassDescriptor *base = hierarchy->baseClassArray[i];
    if (!decorated_equal(base->typeDescriptor, src))
      continue;
    if (subobject_address(complete, base) != src_address)
      continue;
    src_found = true;
    if (!(base->attributes & BCD_PRIVATE_ON_PATH))
      src_public = true;
  }

  // Locate the target subobject: exactly one distinct address,
  // reachable through a public path.
  const char *found = nullptr;
  bool found_public = false;
  bool ambiguous = false;
  for (int i = 0; i < hierarchy->numBaseClasses; ++i) {
    const BaseClassDescriptor *base = hierarchy->baseClassArray[i];
    if (!decorated_equal(base->typeDescriptor, target))
      continue;
    const char *address = subobject_address(complete, base);
    if (!found) {
      found = address;
      found_public = !(base->attributes & BCD_PRIVATE_ON_PATH);
    } else if (address != found) {
      ambiguous = true;
    } else if (!(base->attributes & BCD_PRIVATE_ON_PATH)) {
      found_public = true;
    }
  }

  if (!src_found || !src_public || !found || ambiguous ||
      !found_public) {
    if (is_reference)
      terminate(); // bad_cast once exceptions land (stage E3)
    return nullptr;
  }
  return const_cast<char *>(found);
}
