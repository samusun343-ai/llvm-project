//===-- msvc_abi_mangle.cpp - Microsoft C++ ABI mangling check ---*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Compile-only check for the opt-in Microsoft C++ ABI flavour of
// WinCE (--target=armv5te-unknown-wince-msvc, design/msvc-abi.md
// Phase 1).  No headers, no exceptions, no RTTI use, no
// function-local statics, no abstract classes: Phase 1 covers
// Microsoft mangling + Microsoft record layout, with exceptions
// defaulted off by the driver.  RTTI defaults on since stage R1
// (design/msvc-eh-rtti.md), so the polymorphic Shape below also
// carries ??_R tables; build-msvc-rtti.sh covers the runtime.
//
// build-msvc-abi-mangle.sh verifies the emitted symbol names
// (e.g. ?add@Sample@@QAAHH@Z for "public: int Sample::add(int)",
// with no asm label) and that no Itanium / __cxa_ /
// _CxxThrowException / _Init_thread symbols appear.  The
// same source compiled for the default WinCE triple must produce
// Itanium names instead (default-ABI contamination control).
//
//===----------------------------------------------------------------------===//

#if !defined(UNDER_CE) || !defined(_WIN32_WCE)
#error "WinCE predefined macros missing"
#endif
#if defined(_MSC_VER) && !defined(ALLOW_MSC_VER)
#error "_MSC_VER must not be defined by default (opt-in only)"
#endif
static_assert(sizeof(wchar_t) == 2, "wchar_t is 2 bytes");

// ---- record layout --------------------------------------------------

// Single empty base: optimized away in both ABIs.
struct EmptyA {};
struct EmptyB {};
struct OneEmptyBase : EmptyA {
  int x;
};
static_assert(sizeof(OneEmptyBase) == 4, "single empty base optimized");

// Multiple empty bases: the Microsoft ABI does not apply the
// empty-base optimization here (that needs
// __declspec(empty_bases)); the empty bases occupy space, so
// the int is pushed to offset 4 and sizeof is 8.  The Itanium
// ABI gives 4.  This is the check that
// HasMicrosoftRecordLayout is really on -- Microsoft mangling
// with Itanium layout would silently pass every name check
// below.  Only asserted for the Microsoft flavour (the script
// defines MSVC_ABI_EXPECTED for that compile only).
struct TwoEmptyBases : EmptyA, EmptyB {
  int x;
};
#ifdef MSVC_ABI_EXPECTED
static_assert(sizeof(TwoEmptyBases) == 8,
              "Microsoft record layout: no EBO for multiple empty bases");
#endif
TwoEmptyBases two_empty_bases;

// ---- mangling -------------------------------------------------------

struct Sample {
  int base;

public:
  Sample(int b);
  ~Sample();
  int add(int x);
  int get() const;
  static int twice(int x);

private:
  int secret_;
};

Sample::Sample(int b) : base(b), secret_(b + 1) {}
Sample::~Sample() {}
int Sample::add(int x) { return base + x; }
int Sample::get() const { return secret_; }
int Sample::twice(int x) { return x * 2; }

namespace wince_msvc {
int free_add(int a, int b) { return a + b; }
} // namespace wince_msvc

template <typename T> T add_t(T a, T b) { return a + b; }
int use_template(int a, int b) { return add_t<int>(a, b); }

int sample_global = 42;

// A concrete polymorphic class: the vtable must be emitted
// with RTTI data (??_R4 CompleteObjectLocator in the slot
// before it, referencing the type_info vftable) because the
// driver defaults RTTI on for this flavour.
struct Shape {
  virtual int area();
  int tag;
};
int Shape::area() { return tag; }
int use_shape() {
  Shape s;
  s.tag = 3;
  return s.area();
}
