//===-- msvc_rtti.cpp - RTTI check for the WinCE MSVC ABI -------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Stages R1/R2 of design/msvc-eh-rtti.md: RTTI generation is
// on by default for --target=armv5te-unknown-wince-msvc, and
// libwince-msvc-rt.a (wince-sysroot/crt/msvc_*.cpp) supplies
// type_info, __RTtypeid, __RTCastToVoid and __RTDynamicCast.  This source is
// linked -nostdlib by build-msvc-rtti.sh, so it provides its
// own malloc/free/abort/memcpy/memset/strlen stubs, plus the
// _Unwind_*/emutls stubs the exception runtime members of the
// archive reference since stage E3 made a failed reference
// dynamic_cast throw bad_cast (that path is exercised by
// build-msvc-eh.sh, not here); in a real sysroot link those
// come from libc/libunwind/compiler-rt.  rtti_entry() returns 0
// when every check passes, otherwise a small failure code.  CI
// links and inspects the PE; running it is part of the deferred
// QEMU pass.
//
//===----------------------------------------------------------------------===//

#include "msvc_type_info.h"

// ---- stubs for the -nostdlib link ---------------------------------------

extern "C" void abort() {
  for (;;) {
  }
}

// libunwind/emutls entry points the exception runtime members
// of libwince-msvc-rt.a reference (pulled in since E3: a
// failed reference dynamic_cast throws bad_cast through
// _CxxThrowException).  Real ones come from libunwind.a and
// compiler-rt builtins in a sysroot link.
extern "C" int _Unwind_RaiseException(void *) { return 5; }
extern "C" void _Unwind_Resume(void *) {}
extern "C" int __gnu_unwind_frame(void *, void *) { return 0; }
extern "C" unsigned _Unwind_GetLanguageSpecificData(void *) { return 0; }
extern "C" unsigned _Unwind_GetRegionStart(void *) { return 0; }
extern "C" int _Unwind_VRS_Get(void *, int, unsigned, int, void *) {
  return 0;
}
extern "C" int _Unwind_VRS_Set(void *, int, unsigned, int, void *) {
  return 0;
}
extern "C" int __aeabi_unwind_cpp_pr0(int, void *, void *) { return 8; }
extern "C" int __aeabi_unwind_cpp_pr1(int, void *, void *) { return 8; }
extern "C" int __aeabi_unwind_cpp_pr2(int, void *, void *) { return 8; }
struct EmutlsControl {
  __SIZE_TYPE__ size;
  __SIZE_TYPE__ align;
  __SIZE_TYPE__ index;
  void *templ;
};
static char emutls_storage[256];
extern "C" void *__emutls_get_address(EmutlsControl *control) {
  char *dst = emutls_storage;
  const char *src = static_cast<const char *>(control->templ);
  if (src)
    for (__SIZE_TYPE__ i = 0; i < control->size; ++i)
      dst[i] = src[i];
  return emutls_storage;
}

static char heap[8192];
static unsigned heap_used;

extern "C" void *malloc(__SIZE_TYPE__ size) {
  size = (size + 7) & ~static_cast<__SIZE_TYPE__>(7);
  if (size > sizeof(heap) - heap_used)
    return nullptr;
  void *p = heap + heap_used;
  heap_used += static_cast<unsigned>(size);
  return p;
}

extern "C" void free(void *) {}

// calloc: the emutls control for the exception runtime's
// per-thread state references it (msvc_eh.o, pulled in since
// E3).  Defined after memset below via a forward declaration
// of the stub heap allocator pattern used there.
extern "C" void *memset(void *dst, int c, __SIZE_TYPE__ n);
extern "C" void *calloc(__SIZE_TYPE__ n, __SIZE_TYPE__ size) {
  void *p = malloc(n * size);
  if (p)
    memset(p, 0, n * size);
  return p;
}

extern "C" void *memcpy(void *dst, const void *src, __SIZE_TYPE__ n) {
  char *d = static_cast<char *>(dst);
  const char *s = static_cast<const char *>(src);
  while (n--)
    *d++ = *s++;
  return dst;
}

extern "C" void *memset(void *dst, int c, __SIZE_TYPE__ n) {
  char *d = static_cast<char *>(dst);
  while (n--)
    *d++ = static_cast<char>(c);
  return dst;
}

// AEABI spellings the compiler emits for memcpy/memset on ARM;
// in a real link compiler-rt builtins provides them.
extern "C" void __aeabi_memcpy(void *dst, const void *src,
                               __SIZE_TYPE__ n) {
  memcpy(dst, src, n);
}
extern "C" void __aeabi_memcpy4(void *dst, const void *src,
                                __SIZE_TYPE__ n) {
  memcpy(dst, src, n);
}
extern "C" void __aeabi_memcpy8(void *dst, const void *src,
                                __SIZE_TYPE__ n) {
  memcpy(dst, src, n);
}
extern "C" void __aeabi_memmove(void *dst, const void *src,
                                __SIZE_TYPE__ n) {
  char *d = static_cast<char *>(dst);
  const char *s = static_cast<const char *>(src);
  if (d < s) {
    while (n--)
      *d++ = *s++;
  } else {
    d += n;
    s += n;
    while (n--)
      *--d = *--s;
  }
}
extern "C" void __aeabi_memset(void *dst, __SIZE_TYPE__ n, int c) {
  memset(dst, c, n);
}
extern "C" void __aeabi_memset4(void *dst, __SIZE_TYPE__ n, int c) {
  memset(dst, c, n);
}
extern "C" void __aeabi_memset8(void *dst, __SIZE_TYPE__ n, int c) {
  memset(dst, c, n);
}
extern "C" void __aeabi_memclr(void *dst, __SIZE_TYPE__ n) {
  memset(dst, 0, n);
}
extern "C" void __aeabi_memclr4(void *dst, __SIZE_TYPE__ n) {
  memset(dst, 0, n);
}
extern "C" void __aeabi_memclr8(void *dst, __SIZE_TYPE__ n) {
  memset(dst, 0, n);
}

extern "C" __SIZE_TYPE__ strlen(const char *s) {
  __SIZE_TYPE__ n = 0;
  while (s[n])
    ++n;
  return n;
}

// ---- test classes --------------------------------------------------------

struct Base {
  virtual ~Base();
  int b;
};
Base::~Base() {}

struct Derived : Base {
  int d;
};
struct Derived2 : Base {
  int d2;
};
struct Multiple : Derived, Derived2 {
  int m;
};

struct VBase {
  virtual ~VBase();
  int v;
};
VBase::~VBase() {}
struct Left : virtual VBase {
  int l;
};
struct Right : virtual VBase {
  int r;
};
struct Diamond : Left, Right {
  int dd;
};

// Abstract base: its vftable references _purecall.
struct Shape {
  virtual ~Shape();
  virtual int area() = 0;
};
Shape::~Shape() {}
struct Square : Shape {
  int side;
  int area() override { return side * side; }
};

namespace ns {
struct Bar {
  int x;
};
} // namespace ns

// Private inheritance: casts from/to the private base subobject
// must fail at run time.
struct PrivBase {
  virtual ~PrivBase();
  int p;
};
PrivBase::~PrivBase() {}
struct PrivDerived : private PrivBase {
  int pd;
  PrivBase *get() { return this; }
};
struct PrivMost : PrivDerived {
  int pm;
};
struct MixPriv : PrivDerived, Derived {
  int mp;
};

// Ambiguous target: AmbBase occurs twice in AmbBoth.
struct AmbBase {
  virtual ~AmbBase();
  int a;
};
AmbBase::~AmbBase() {}
struct AmbLeft : AmbBase {
  int al;
};
struct AmbRight : AmbBase {
  int ar;
};
struct AmbBoth : AmbLeft, AmbRight, Derived {
  int ab;
};

// Unique but private target.
struct PrivTargetBase {
  virtual ~PrivTargetBase();
  int pt;
};
PrivTargetBase::~PrivTargetBase() {}
struct PrivTarget : private PrivTargetBase {
  int ptd;
};
struct PrivTargetMost : PrivTarget, Derived {
  int ptm;
};

static bool str_equal(const char *a, const char *b) {
  while (*a && *a == *b) {
    ++a;
    ++b;
  }
  return *a == *b;
}

extern "C" int rtti_entry() {
  Derived derived;
  Base *base = &derived;

  // typeid on a polymorphic object finds the most-derived type.
  if (!(typeid(*base) == typeid(Derived)))
    return 1;
  if (typeid(*base) == typeid(Base))
    return 2;
  if (typeid(*base) != typeid(Derived))
    return 3;
  if (typeid(Base) == typeid(Derived))
    return 4;

  // name(): undecorated for the frequent shapes, stable across
  // calls (cached in the descriptor spare field).
  if (!str_equal(typeid(Derived).name(), "struct Derived"))
    return 5;
  if (typeid(Derived).name() != typeid(Derived).name())
    return 6;
  if (!str_equal(typeid(ns::Bar).name(), "struct ns::Bar"))
    return 7;
  if (!str_equal(typeid(int).name(), "int"))
    return 8;
  if (!str_equal(typeid(Derived *).name(), "struct Derived *"))
    return 9;
  if (!str_equal(typeid(const Derived *).name(),
                 "const struct Derived *"))
    return 10;
  if (!str_equal(typeid(Derived).raw_name(), ".?AUDerived@@"))
    return 11;

  // before()/hash_code() follow the decorated name.
  if (typeid(Base).before(typeid(Derived)) ==
      typeid(Derived).before(typeid(Base)))
    return 12;
  if (typeid(Derived).hash_code() != typeid(*base).hash_code())
    return 13;
  if (typeid(Base).hash_code() == typeid(Derived).hash_code())
    return 14;

  // dynamic_cast<void*> finds the complete object, including
  // through multiple and virtual inheritance.
  if (dynamic_cast<void *>(base) != static_cast<void *>(&derived))
    return 15;
  Multiple multiple;
  Derived2 *second = &multiple;
  if (dynamic_cast<void *>(second) != static_cast<void *>(&multiple))
    return 16;
  Base *base_in_second = second;
  if (!(typeid(*base_in_second) == typeid(Multiple)))
    return 17;
  Diamond diamond;
  Left *left = &diamond;
  if (dynamic_cast<void *>(left) != static_cast<void *>(&diamond))
    return 18;
  VBase *vbase = &diamond;
  if (!(typeid(*vbase) == typeid(Diamond)))
    return 19;

  // Abstract base through a concrete object.
  Square square;
  square.side = 3;
  Shape *shape = &square;
  if (shape->area() != 9)
    return 20;
  if (!(typeid(*shape) == typeid(Square)))
    return 21;
  if (dynamic_cast<void *>(shape) != static_cast<void *>(&square))
    return 22;

  // Null dynamic_cast<void*> stays null.
  Base *null_base = nullptr;
  if (dynamic_cast<void *>(null_base) != nullptr)
    return 23;

  // dynamic_cast downcast / cross-cast / failure (stage R2).
  if (dynamic_cast<Derived *>(base) != &derived)
    return 24;
  if (dynamic_cast<Derived2 *>(base) != nullptr)
    return 25;
  if (dynamic_cast<Shape *>(base) != nullptr)
    return 26;
  Derived *derived_in_multiple = &multiple;
  if (dynamic_cast<Derived2 *>(derived_in_multiple) != second)
    return 27;
  if (dynamic_cast<Multiple *>(base_in_second) != &multiple)
    return 28;
  // The most-derived object has an unambiguous public Derived
  // base, so this succeeds even from the Derived2 branch.
  if (dynamic_cast<Derived *>(base_in_second) != derived_in_multiple)
    return 29;
  if (dynamic_cast<Right *>(left) != static_cast<Right *>(&diamond))
    return 30;
  if (dynamic_cast<Left *>(vbase) != left)
    return 31;
  if (dynamic_cast<Diamond *>(vbase) != &diamond)
    return 32;
  if (dynamic_cast<Diamond *>(left) != &diamond)
    return 33;

  // Reference cast, success path.  (The failure path throws
  // std::bad_cast since stage E3; build-msvc-eh.sh exercises
  // it, this TU is compiled -fno-exceptions.)
  Derived &derived_ref = dynamic_cast<Derived &>(*base);
  if (&derived_ref != &derived)
    return 34;

  // Private source subobject: every cast from it fails, even to
  // the most-derived class or a public sibling base.
  PrivMost priv_most;
  PrivBase *priv_base = priv_most.get();
  if (dynamic_cast<PrivDerived *>(priv_base) != nullptr)
    return 35;
  if (dynamic_cast<PrivMost *>(priv_base) != nullptr)
    return 36;
  MixPriv mix_priv;
  PrivBase *mix_priv_base = mix_priv.get();
  if (dynamic_cast<Derived *>(mix_priv_base) != nullptr)
    return 37;
  // ...while the public sibling can still cross-cast to the
  // (public) PrivDerived subobject.
  Derived *mix_derived = &mix_priv;
  if (dynamic_cast<PrivDerived *>(mix_derived) !=
      static_cast<PrivDerived *>(&mix_priv))
    return 38;

  // Ambiguous target fails; the unambiguous branches succeed.
  AmbBoth amb_both;
  Derived *amb_derived = &amb_both;
  if (dynamic_cast<AmbBase *>(amb_derived) != nullptr)
    return 39;
  if (dynamic_cast<AmbLeft *>(amb_derived) !=
      static_cast<AmbLeft *>(&amb_both))
    return 40;

  // Unique but private target fails; its public derived class
  // succeeds.
  PrivTargetMost priv_target_most;
  Derived *pt_derived = &priv_target_most;
  if (dynamic_cast<PrivTargetBase *>(pt_derived) != nullptr)
    return 41;
  if (dynamic_cast<PrivTarget *>(pt_derived) !=
      static_cast<PrivTarget *>(&priv_target_most))
    return 42;

  // Null pointer cast stays null.
  if (dynamic_cast<Derived *>(null_base) != nullptr)
    return 43;

  return 0;
}
