//===-- msvc_eh.cpp - exception check for the WinCE MSVC ABI --*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Stages E1-E3 of design/msvc-eh-rtti.md: C++ exceptions for
// --target=armv5te-unknown-wince-msvc, Microsoft type system
// over EHABI landingpads (__wince_msvc_personality_v0 in
// libwince-msvc-rt.a).  This source is linked -nostdlib by
// build-msvc-eh.sh with the malloc/free/abort and
// _Unwind_*/emutls stubs of msvc_eh_stubs.cpp; in a real
// sysroot link those come from libc/libunwind/compiler-rt.  eh_entry() returns 0
// when every check passes, otherwise a small failure code.
// CI links and inspects the PE and runs the host-side fake
// verification of the personality (msvc_eh_host_test.cpp);
// running this binary is part of the deferred QEMU pass.
//
// E2 adds virtual-base catch adjustment, function-try-blocks
// (constructor, destructor, plain function), nested handlers,
// and a noexcept function whose escaping exception must reach
// std::terminate.  E3 executes that path under a set_terminate
// handler (which longjmps back, test scaffolding below) and
// adds std::exception/bad_alloc/bad_cast/bad_typeid,
// set_unexpected/unexpected and the new-handler retry loop.
//
// Known deviation exercised nowhere here on purpose:
// catch(T *) also catches a thrown const T * (the landingpad
// type table has no room for the pointee-const flag).
//
//===----------------------------------------------------------------------===//

#include "msvc_exception.h"
#include "msvc_type_info.h"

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

// Function-try-block on a destructor: the handler runs for
// what the destructor body throws, but completing the handler
// implicitly rethrows (as with a constructor), and the
// rethrown exception escaping the implicitly noexcept
// destructor calls std::terminate.  The E3 check below
// executes that path under a set_terminate handler.
static int dtor_handler_runs;
struct DtorTry {
  ~DtorTry() try {
    throw_int();
  } catch (int v) {
    if (v == 42)
      ++dtor_handler_runs;
  }
};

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
// std::terminate, never reach a caller's handler.  The E3
// check below executes it under a set_terminate handler that
// longjmps back; build-msvc-eh.sh also checks the terminate
// reference in the object.
__attribute__((noinline)) static void noexcept_thrower() noexcept {
  throw_int();
}
__attribute__((noinline)) static int noexcept_ok() noexcept { return 3; }
static_assert(noexcept(noexcept_ok()), "noexcept operator");


// ---- E3: std::exception family and handler registries -------------------

static bool str_equal(const char *a, const char *b) {
  while (*a && *a == *b) {
    ++a;
    ++b;
  }
  return *a == *b;
}

// Minimal AAPCS setjmp/longjmp scaffolding so terminate and
// unexpected handlers can transfer control back to the check
// instead of aborting (the -nostdlib link has no libc setjmp).
// Callee-saved registers r4-r11, sp and lr; soft-float code
// has no VFP state to save.
struct JumpBuffer {
  unsigned regs[10];
};
extern "C" int wince_eh_setjmp(JumpBuffer *buffer);
extern "C" [[noreturn]] void wince_eh_longjmp(JumpBuffer *buffer, int value);
__asm__(".text\n"
        ".globl wince_eh_setjmp\n"
        "wince_eh_setjmp:\n"
        "  stmia r0, {r4-r11}\n"
        "  str sp, [r0, #32]\n"
        "  str lr, [r0, #36]\n"
        "  mov r0, #0\n"
        "  bx lr\n"
        ".globl wince_eh_longjmp\n"
        "wince_eh_longjmp:\n"
        "  ldmia r0, {r4-r11}\n"
        "  ldr sp, [r0, #32]\n"
        "  ldr lr, [r0, #36]\n"
        "  movs r0, r1\n"
        "  moveq r0, #1\n"
        "  bx lr\n");

static JumpBuffer handler_jump;
static int terminate_handler_runs;
static void terminate_handler_fn() {
  ++terminate_handler_runs;
  wince_eh_longjmp(&handler_jump, 1);
}

static int noexcept_terminate() {
  terminate_handler_runs = 0;
  std::terminate_handler old = std::set_terminate(&terminate_handler_fn);
  if (std::get_terminate() != &terminate_handler_fn) {
    std::set_terminate(old);
    return -1;
  }
  if (wince_eh_setjmp(&handler_jump) == 0) {
    try {
      noexcept_thrower();
    } catch (...) {
      std::set_terminate(old);
      return -2; // must terminate, not reach this handler
    }
    std::set_terminate(old);
    return -3; // must not return at all
  }
  std::set_terminate(old);
  if (std::get_terminate() != old)
    return -4;
  return terminate_handler_runs == 1 ? 0 : -5;
}

static int dtor_try_terminate() {
  dtor_handler_runs = 0;
  terminate_handler_runs = 0;
  std::terminate_handler old = std::set_terminate(&terminate_handler_fn);
  if (wince_eh_setjmp(&handler_jump) == 0) {
    {
      DtorTry value;
      (void)value;
    }
    std::set_terminate(old);
    return -1; // handler rethrows out of the noexcept destructor
  }
  std::set_terminate(old);
  return dtor_handler_runs == 1 && terminate_handler_runs == 1 ? 0 : -2;
}

static int unexpected_handler_runs;
static void unexpected_handler_fn() {
  ++unexpected_handler_runs;
  wince_eh_longjmp(&handler_jump, 1);
}

static int unexpected_paths() {
  // Installed unexpected handler runs.
  unexpected_handler_runs = 0;
  std::unexpected_handler old_unexpected =
      std::set_unexpected(&unexpected_handler_fn);
  if (std::get_unexpected() != &unexpected_handler_fn) {
    std::set_unexpected(old_unexpected);
    return -1;
  }
  if (wince_eh_setjmp(&handler_jump) == 0) {
    std::unexpected();
    std::set_unexpected(old_unexpected);
    return -2;
  }
  std::set_unexpected(old_unexpected);
  if (unexpected_handler_runs != 1)
    return -3;
  // Default unexpected (null handler) calls terminate.
  terminate_handler_runs = 0;
  std::terminate_handler old_terminate =
      std::set_terminate(&terminate_handler_fn);
  std::set_unexpected(nullptr);
  if (std::get_unexpected() != nullptr) {
    std::set_terminate(old_terminate);
    return -4;
  }
  if (wince_eh_setjmp(&handler_jump) == 0) {
    std::unexpected();
    std::set_terminate(old_terminate);
    return -5;
  }
  std::set_terminate(old_terminate);
  std::set_unexpected(old_unexpected);
  return terminate_handler_runs == 1 ? 0 : -6;
}

struct CastBase {
  virtual ~CastBase() {}
};
struct CastDerived : CastBase {};
struct CastOther : CastBase {};

__attribute__((noinline)) static CastBase *make_cast_other() {
  static CastOther other;
  return &other;
}

static int bad_cast_thrown() {
  try {
    CastDerived &derived = dynamic_cast<CastDerived &>(*make_cast_other());
    (void)derived;
    return -1;
  } catch (const std::bad_cast &e) {
    if (!str_equal(e.what(), "bad cast"))
      return -2;
  } catch (const std::exception &) {
    return -3; // bad_cast handler above must win
  }
  // The same failure caught by the std::exception base.
  try {
    CastDerived &derived = dynamic_cast<CastDerived &>(*make_cast_other());
    (void)derived;
    return -4;
  } catch (const std::exception &e) {
    if (!str_equal(e.what(), "bad cast"))
      return -5;
  }
  return 0;
}

__attribute__((noinline)) static const type_info &
typeid_of(CastBase *object) {
  return typeid(*object);
}

static int bad_typeid_thrown() {
  try {
    (void)typeid_of(nullptr);
    return -1;
  } catch (const std::bad_typeid &e) {
    if (!str_equal(e.what(), "bad typeid"))
      return -2;
  } catch (const std::exception &) {
    return -3;
  }
  return 0;
}

// Defined in msvc_eh_stubs.cpp as 1 << 30.  External and
// volatile so the compiler cannot constant-fold the huge
// allocation into a direct throw/null: the operator new
// failure path itself is what is being checked.
extern volatile __SIZE_TYPE__ wince_eh_huge_size;
#define huge_size wince_eh_huge_size

// Make an allocation observable so the compiler cannot
// elide it (and with it the failure path being checked): the
// pointer escapes to a volatile global.
static char *volatile allocation_sink;
static bool use_allocation(char *p) {
  if (!p)
    return false;
  allocation_sink = p;
  p[0] = 7;
  bool ok = allocation_sink[0] == 7;
  delete[] allocation_sink;
  allocation_sink = nullptr;
  return ok;
}

static int bad_alloc_thrown() {
  try {
    char *p = new char[huge_size];
    if (use_allocation(p))
      return -1;
    return -1;
  } catch (const std::bad_alloc &e) {
    if (!str_equal(e.what(), "bad allocation"))
      return -2;
  } catch (const std::exception &) {
    return -3;
  }
  try {
    int *p = new int[huge_size / sizeof(int)];
    allocation_sink = reinterpret_cast<char *>(p);
    p[0] = 7;
    if (allocation_sink[0] != 7)
      return -4;
    delete[] p;
    allocation_sink = nullptr;
    return -4;
  } catch (const std::exception &e) {
    if (!str_equal(e.what(), "bad allocation"))
      return -5;
  }
  // nothrow forms return null and never throw.
  if (use_allocation(new (std::nothrow) char[huge_size]))
    return -6;
  return 0;
}

static int new_handler_runs;
static void throwing_new_handler() {
  ++new_handler_runs;
  throw Error(21);
}
static void clearing_new_handler() {
  ++new_handler_runs;
  std::set_new_handler(nullptr);
}

static int new_handler_paths() {
  // A handler that throws: its exception propagates out of
  // operator new.
  new_handler_runs = 0;
  std::new_handler old = std::set_new_handler(&throwing_new_handler);
  if (std::get_new_handler() != &throwing_new_handler) {
    std::set_new_handler(old);
    return -1;
  }
  try {
    char *p = new char[huge_size];
    if (use_allocation(p)) {
      std::set_new_handler(old);
      return -2;
    }
    std::set_new_handler(old);
    return -2;
  } catch (const Error &e) {
    if (e.code != 21 || new_handler_runs != 1) {
      std::set_new_handler(old);
      return -3;
    }
  }
  // A handler that clears itself and returns: the retry fails
  // again and operator new throws bad_alloc.
  new_handler_runs = 0;
  std::set_new_handler(&clearing_new_handler);
  try {
    char *p = new char[huge_size];
    if (use_allocation(p)) {
      std::set_new_handler(old);
      return -4;
    }
    std::set_new_handler(old);
    return -4;
  } catch (const std::bad_alloc &) {
    if (new_handler_runs != 1 || std::get_new_handler() != nullptr) {
      std::set_new_handler(old);
      return -5;
    }
  }
  std::set_new_handler(old);
  return 0;
}

static int exception_messages() {
  std::exception plain;
  if (!str_equal(plain.what(), "Unknown exception"))
    return -1;
  std::exception custom("custom message");
  if (!str_equal(custom.what(), "custom message"))
    return -2;
  std::exception copied = custom;
  if (!str_equal(copied.what(), "custom message") ||
      copied.what() == custom.what())
    return -3; // message is copied, not shared
  std::exception assigned;
  assigned = custom;
  if (!str_equal(assigned.what(), "custom message"))
    return -4;
  std::bad_alloc custom_alloc("custom alloc");
  if (!str_equal(custom_alloc.what(), "custom alloc"))
    return -5;
  try {
    throw std::exception("thrown message");
  } catch (const std::exception &e) {
    if (!str_equal(e.what(), "thrown message"))
      return -6;
  }
  if (std::uncaught_exceptions() != 0)
    return -7;
  return 0;
}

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
  check(function_try_plain(false) == 1, 14);
  check(function_try_plain(true) == 42, 15);
  check(nested_handlers() == 0, 16);
  check(noexcept_ok() == 3, 17);
  check(exception_messages() == 0, 18);
  check(bad_cast_thrown() == 0, 19);
  check(bad_typeid_thrown() == 0, 20);
  check(bad_alloc_thrown() == 0, 21);
  check(new_handler_paths() == 0, 22);
  // Terminate paths last: the exception escaping the noexcept
  // function is still in flight when the handler longjmps out,
  // which leaves the uncaught count raised.
  check(noexcept_terminate() == 0, 23);
  check(dtor_try_terminate() == 0, 13);
  check(unexpected_paths() == 0, 24);
  return failures;
}
