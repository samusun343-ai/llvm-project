//===-- msvc_eh_internal.h - MS EH table layout (WinCE) -------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Layout of the Microsoft-ABI exception tables clang emits for
// the WinCE MSVC flavour (32-bit, absolute pointers, no
// image-relative fields), shared by the runtime pieces in
// libwince-msvc-rt.a (design/msvc-eh-rtti.md section 4).
//
// Exceptions in this flavour are not WinEH/SEH: the Microsoft
// type system below (ThrowInfo / CatchableType / TypeDescriptor
// name matching) is transported over ARM EHABI landingpads by
// __wince_msvc_personality_v0.  The tables are only guaranteed
// self-consistent within a process built with this toolchain:
// the device exports no throw or frame-handler entry points, so
// exceptions cannot cross into device-side code.
//
//===----------------------------------------------------------------------===//

#ifndef WINCE_MSVC_EH_INTERNAL_H
#define WINCE_MSVC_EH_INTERNAL_H

#include "msvc_rtti_internal.h"

namespace wince_msvc_eh {

using wince_msvc_rtti::TypeDescriptor;

// One way the thrown object may be caught.  The array in
// ThrowInfo lists the most-derived type first, then every
// unambiguous public base (as the corresponding pointer type
// when a pointer is thrown), then void* for pointer throws.
struct CatchableType {
  int flags; // 1 = scalar, 4 = has virtual bases, 16 = std::bad_alloc
  const TypeDescriptor *typeDescriptor;
  int nonVirtualAdjustment; // byte offset of the subobject
  int offsetToVBPtr;        // vbptr offset in the object, -1 if none
  int vbTableIndex;         // byte offset of the vbtable entry
  int size;                 // size of this catchable form
  // Copy constructor for the catchable form, or null.  For the
  // most-derived entry this constructs the heap copy of the
  // exception object; its signature is the Microsoft-ABI copy
  // constructor (this, source), which is what we call.
  void *copyCtor;
};

struct CatchableTypeArray {
  int numEntries;
  // Inline array of numEntries pointers, NOT a pointer to an
  // array: MicrosoftCXXABI::getCatchableTypeArrayType emits
  // { int, [N x ptr] } and ThrowInfo points at that object.
  // Declaring this as a pointer made entries[0] dereference
  // the first CatchableType's flags word as an address, so
  // every throw faulted in copyExceptionObject before
  // unwinding even started (QEMU wedge, 2026-12-14; the host
  // fake test hand-built the pointer form and so agreed with
  // the wrong layout).
  const CatchableType *const entries[1]; // numEntries in the real object
};

struct ThrowInfo {
  int flags; // 1 = const, 2 = volatile, 4 = unaligned (thrown type)
  // Destructor of the thrown type, or null.  Microsoft-ABI
  // complete-object destructor: (this) with the usual hidden
  // argument conventions of a non-virtual member function.
  void (*cleanupFn)(void *);
  void *forwardCompat; // unused, null
  const CatchableTypeArray *catchableTypeArray;
};

} // namespace wince_msvc_eh

#endif // WINCE_MSVC_EH_INTERNAL_H
