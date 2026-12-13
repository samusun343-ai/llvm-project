//===-- msvc_eh.cpp - exception check for the WinCE MSVC ABI --*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Stages E1/E2 of design/msvc-eh-rtti.md: C++ exceptions for
// --target=armv5te-unknown-wince-msvc, Microsoft type system
// over EHABI landingpads (__wince_msvc_personality_v0 in
// libwince-msvc-rt.a).  This source is linked -nostdlib by
// build-msvc-eh.sh, so it provides its own malloc/free/abort
// and _Unwind_*/emutls stubs; in a real sysroot link those
// come from libc/libunwind/compiler-rt.  eh_entry() returns 0
// when every check passes, otherwise a small failure code.
// CI links and inspects the PE and runs the host-side fake
// verification of the personality (msvc_eh_host_test.cpp);
// running this binary is part of the deferred QEMU pass.
//
// E2 adds virtual-base catch adjustment, function-try-blocks
// (constructor, destructor, plain function), nested handlers,
// and a noexcept function whose escaping exception must reach
// std::terminate (compile/link checked here; executing that
// path needs the set_terminate registry of stage E3, so
// eh_entry only calls the non-throwing noexcept function).
//
// Known deviation exercised nowhere here on purpose:
// catch(T *) also catches a thrown const T * (the landingpad
// type table has no room for the pointee-const flag).
//
//===----------------------------------------------------------------------===//

// ---- stubs for the -nostdlib link ---------------------------------------

extern "C" void abort() {
  for (;;) {
  }
}

static char heap[16384];
static unsigned heap_used;

extern "C" void *malloc(__SIZE_TYPE__ size) {
  size = (size + 15) & ~static_cast<__SIZE_TYPE__>(15);
  if (size > sizeof(heap) - heap_used)
    return nullptr;
  void *p = heap + heap_used;
  heap_used += static_cast<unsigned>(size);
  return p;
}

extern "C" void free(void *) {}
extern "C" void *calloc(__SIZE_TYPE__ n, __SIZE_TYPE__ size);
extern "C" __SIZE_TYPE__ strlen(const char *s) {
  __SIZE_TYPE__ n = 0;
  while (s[n])
    ++n;
  return n;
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
extern "C" void __aeabi_memcpy(void *dst, const void *src, __SIZE_TYPE__ n) {
  memcpy(dst, src, n);
}
extern "C" void __aeabi_memcpy4(void *dst, const void *src, __SIZE_TYPE__ n) {
  memcpy(dst, src, n);
}
extern "C" void __aeabi_memset(void *dst, __SIZE_TYPE__ n, int c) {
  memset(dst, c, n);
}
extern "C" void __aeabi_memclr(void *dst, __SIZE_TYPE__ n) {
  memset(dst, 0, n);
}

extern "C" void *calloc(__SIZE_TYPE__ n, __SIZE_TYPE__ size) {
  void *p = malloc(n * size);
  if (p)
    memset(p, 0, n * size);
  return p;
}

// libunwind entry points the personality/throw runtime
// reference.  Real ones come from libunwind.a in a sysroot
// link; these stubs only close the -nostdlib link.
extern "C" int _Unwind_RaiseException(void *) { return 5; }
extern "C" void _Unwind_Resume(void *) {}
extern "C" unsigned _Unwind_GetLanguageSpecificData(void *) { return 0; }
extern "C" unsigned _Unwind_GetRegionStart(void *) { return 0; }
extern "C" int _Unwind_VRS_Get(void *, int, unsigned, int, void *) {
  return 0;
}
extern "C" int _Unwind_VRS_Set(void *, int, unsigned, int, void *) {
  return 0;
}
// Compact-model personalities for frames without landing
// pads; libunwind provides the real ones in a sysroot link.
extern "C" int __aeabi_unwind_cpp_pr0(int, void *, void *) { return 8; }
extern "C" int __aeabi_unwind_cpp_pr1(int, void *, void *) { return 8; }
extern "C" int __aeabi_unwind_cpp_pr2(int, void *, void *) { return 8; }

// emulated TLS for the runtime's per-thread state.  The real
// __emutls_get_address comes from compiler-rt builtins; this
// single-context stub matches the control layout
// {size, align, index, template}.
struct EmutlsControl {
  __SIZE_TYPE__ size;
  __SIZE_TYPE__ align;
  __SIZE_TYPE__ index;
  void *templ;
};
static char emutls_storage[256];
extern "C" void *__emutls_get_address(EmutlsControl *control) {
  if (control->templ)
    memcpy(emutls_storage, control->templ, control->size);
  return emutls_storage;
}

// ---- checks --------------------------------------------------------------

static int failures;
static void check(bool ok, int code) {
  if (!ok && !failures)
    failures = code;
}

static int dtor_order[8];
static int dtor_count;

struct Guard {
  int id;
  explicit Guard(int i) : id(i) {}
  ~Guard() { dtor_order[dtor_count++] = id; }
};

static int error_copies;
struct Error {
  int code;
  explicit Error(int c) : code(c) {}
  Error(const Error &other) : code(other.code) { ++error_copies; }
  ~Error() { dtor_order[dtor_count++] = 90; }
};

struct Base {
  int a;
  virtual ~Base() {}
};
struct Derived : Base {
  int b;
  explicit Derived(int v) { a = v; b = v + 1; }
};

// Second base at a non-zero offset: catching it exercises the
// CatchableType non-virtual adjustment.
struct Left {
  int x;
  virtual ~Left() {}
};
struct Right {
  int y;
  virtual ~Right() {}
};
struct Both : Left, Right {
  explicit Both(int v) {
    x = v;
    y = v + 2;
  }
};

__attribute__((noinline)) static void throw_int() { throw 42; }
__attribute__((noinline)) static void throw_error() { throw Error(7); }
__attribute__((noinline)) static void throw_derived() { throw Derived(5); }
__attribute__((noinline)) static void throw_both() { throw Both(5); }
__attribute__((noinline)) static void throw_pointer() {
  static Both both(9);
  throw &both; // Both*: catching Right* must adjust the value
}

static int catch_scalar() {
  try {
    throw_int();
  } catch (int v) {
    return v;
  } catch (...) {
    return -1;
  }
  return -2;
}

static int catch_class_by_ref() {
  try {
    throw_error();
  } catch (const Error &e) {
    return e.code;
  }
  return -1;
}

static int catch_class_by_value() {
  try {
    throw_error();
  } catch (Error e) {
    return e.code; // copy-constructed from the exception object
  }
  return -1;
}

static int catch_base() {
  try {
    throw_derived();
  } catch (const Base &b) {
    return b.a;
  }
  return -1;
}

static int catch_second_base() {
  try {
    throw_both();
  } catch (const Right &r) {
    return r.y;
  }
  return -1;
}

static int catch_pointer() {
  try {
    throw_pointer();
  } catch (Right *p) {
    return p->y;
  }
  return -1;
}

static int cleanup_and_rethrow() {
  dtor_count = 0;
  try {
    try {
      Guard g1(1);
      Guard g2(2);
      throw_int();
    } catch (int) {
      Guard g3(3);
      throw; // rethrow: g3 destroyed, then outer handler
    }
  } catch (int v) {
    if (v != 42)
      return -1;
  }
  // Destruction order: g2, g1 (unwinding), g3 (rethrow).
  if (dtor_count != 3 || dtor_order[0] != 2 || dtor_order[1] != 1 ||
      dtor_order[2] != 3)
    return -2;
  return 0;
}

static int catch_all() {
  try {
    throw_error();
  } catch (...) {
    return 1;
  }
  return -1;
}


// Virtual-base catch: the CatchableType for VBase locates the
// shared subobject through the vbptr/vbtable, not a fixed
// offset.
struct VBase {
  int v;
  virtual ~VBase() {}
};
struct VMid1 : virtual VBase {
  int a;
};
struct VMid2 : virtual VBase {
  int b;
};
struct VDerived : VMid1, VMid2 {
  explicit VDerived(int value) {
    v = value;
    a = value + 1;
    b = value + 2;
  }
};

__attribute__((noinline)) static void throw_vderived() {
  throw VDerived(20);
}

static int catch_virtual_base() {
  try {
    throw_vderived();
  } catch (const VBase &base) {
    return base.v;
  }
  return -1;
}

static int catch_virtual_mid() {
  try {
    throw_vderived();
  } catch (const VMid2 &mid) {
    return mid.b + mid.v;
  }
  return -1;
}

// Function-try-block on a constructor: the handler runs when a
// member initializer throws, then the exception is implicitly
// rethrown.  Members declared after the throwing one are not
// constructed and must not be destroyed.
static int owner_handler_runs;
struct Member {
  explicit Member(bool fail) {
    if (fail)
      throw Error(11);
  }
};
struct Owner {
  Member member;
  Guard guard;
  explicit Owner(bool fail) try : member(fail), guard(5) {
  } catch (const Error &) {
    ++owner_handler_runs;
  }
};

static int function_try_ctor() {
  owner_handler_runs = 0;
  dtor_count = 0;
  try {
    Owner owner(true);
    (void)owner;
    return -1;
  } catch (const Error &e) {
    if (e.code != 11)
      return -2;
  }
  if (owner_handler_runs != 1 || dtor_count != 0)
    return -3;
  {
    Owner owner(false);
    (void)owner;
  }
  if (dtor_count != 1 || dtor_order[0] != 5)
    return -4;
  return 0;
}

// Function-try-block on a destructor: the handler catches what
// the destructor body throws, so nothing escapes the (implicitly
// noexcept) destructor.
static int dtor_handler_runs;
struct DtorTry {
  ~DtorTry() try {
    throw_int();
  } catch (int v) {
    if (v == 42)
      ++dtor_handler_runs;
  }
};

static int function_try_dtor() {
  dtor_handler_runs = 0;
  {
    DtorTry value;
    (void)value;
  }
  return dtor_handler_runs == 1 ? 0 : -1;
}

// Function-try-block on a plain function.
__attribute__((noinline)) static int function_try_plain(bool fail) try {
  if (fail)
    throw_int();
  return 1;
} catch (int v) {
  return v;
}

// Nested handlers: the inner handler translates the exception,
// the middle one rethrows it, and a try inside the outer
// handler throws again to a handler outside all three.
static int nested_handlers() {
  int stage = 0;
  try {
    try {
      try {
        throw_int();
      } catch (int) {
        stage = 1;
        throw Error(13);
      }
    } catch (const Error &) {
      stage = 2;
      throw;
    }
  } catch (const Error &e) {
    if (stage != 2 || e.code != 13)
      return -1;
    try {
      throw_int();
    } catch (int v) {
      if (v != 42)
        return -2;
    }
  }
  return 0;
}

// noexcept: an exception escaping this function must call
// std::terminate, never reach a caller's handler.  eh_entry
// does not execute the throwing call yet (stage E3 adds the
// set_terminate registry that makes the path observable); the
// volatile-false call keeps the function, its cleanup
// landingpad and the terminate reference in the object, which
// build-msvc-eh.sh checks.
__attribute__((noinline)) static void noexcept_thrower() noexcept {
  throw_int();
}
__attribute__((noinline)) static int noexcept_ok() noexcept { return 3; }
static_assert(noexcept(noexcept_ok()), "noexcept operator");
static volatile bool run_noexcept_thrower;

// Referenced so LLD defines them; check_ehabi.py verifies
// they bound the .exidx section.  libunwind does this in a
// sysroot link.
extern "C" char __exidx_start;
extern "C" char __exidx_end;

extern "C" int eh_entry() {
  check(&__exidx_start < &__exidx_end, 9);
  check(catch_scalar() == 42, 1);
  check(catch_class_by_ref() == 7, 2);
  check(catch_class_by_value() == 7 && error_copies > 0, 3);
  check(catch_base() == 5, 4);
  check(catch_second_base() == 7, 5);
  check(catch_pointer() == 11, 6);
  check(cleanup_and_rethrow() == 0, 7);
  check(catch_all() == 1, 8);
  check(catch_virtual_base() == 20, 10);
  check(catch_virtual_mid() == 42, 11);
  check(function_try_ctor() == 0, 12);
  check(function_try_dtor() == 0, 13);
  check(function_try_plain(false) == 1, 14);
  check(function_try_plain(true) == 42, 15);
  check(nested_handlers() == 0, 16);
  check(noexcept_ok() == 3, 17);
  if (run_noexcept_thrower)
    noexcept_thrower();
  return failures;
}
