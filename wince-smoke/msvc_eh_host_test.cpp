//===-- msvc_eh_host_test.cpp - host fake check of the EH runtime -*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Stages E1-E3 of design/msvc-eh-rtti.md.  The ARM binary cannot
// run in CI (QEMU measurement is deferred), so this host test
// links the real runtime TU (wince-sysroot/crt/msvc_eh.cpp,
// compiled for the host with -fno-exceptions) against fake
// _Unwind_* entry points and drives the personality directly
// with hand-built LSDA tables: handler match by decorated
// name, catch(...), cleanup-only landing, non-match, foreign
// exception pass-through, base/pointer adjustment, and the
// begin/end-catch + rethrow reference counting, (E2)
// virtual-base adjustment through the vbptr/vbtable, and (E3)
// the terminate/unexpected/new-handler registries, the
// std::exception family and its throw helpers (host-compiled
// msvc_terminate.cpp/msvc_exception.cpp linked in, with fake
// __cxa_throw capturing what the helpers throw).  It verifies
// the runtime logic, not ARM code generation; the ARM side is
// covered by build-msvc-eh.sh (compile + link + PE checks).
//
//===----------------------------------------------------------------------===//

#include "msvc_eh_internal.h"
#include "msvc_exception.h"

#include <csignal>
#include <csetjmp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <sys/wait.h>
#include <unistd.h>

using wince_msvc_eh::CatchableType;
using wince_msvc_eh::CatchableTypeArray;
using wince_msvc_eh::ThrowInfo;
using wince_msvc_rtti::TypeDescriptor;

// ---- runtime entry points under test ----
extern "C" int __wince_msvc_personality_v0(unsigned state, void *unwind,
                                           void *context);
extern "C" void _CxxThrowException(void *object, const ThrowInfo *info);
extern "C" void *__wince_msvc_begin_catch(void *exn);
extern "C" void __wince_msvc_end_catch();
extern "C" int __uncaught_exceptions();

// The real terminate registry (msvc_terminate.cpp) is linked
// in; main installs this handler first so the runtime's
// uncaught/rethrow-without-handler terminate calls longjmp
// back to the test instead of aborting.
static std::jmp_buf terminateJump;
static void terminateLongjmp() { std::longjmp(terminateJump, 1); }

// Fake Itanium throw entry points: the host-compiled
// msvc_exception.cpp throw helpers use them, and capturing the
// thrown type name verifies each helper throws its own type.
static const char *thrownName;
extern "C" void *__cxa_allocate_exception(std::size_t size) {
  return std::malloc(size);
}
extern "C" void __cxa_free_exception(void *object) { std::free(object); }
extern "C" void __cxa_throw(void *, void *typeInfo, void (*)(void *)) {
  thrownName = *reinterpret_cast<const char *const *>(
      static_cast<char *>(typeInfo) + sizeof(void *));
  std::longjmp(terminateJump, 1);
}
extern "C" [[noreturn]] void __wince_msvc_throw_bad_alloc();
extern "C" [[noreturn]] void __wince_msvc_throw_bad_cast();
extern "C" [[noreturn]] void __wince_msvc_throw_bad_typeid();

// ---- fake libunwind ----
struct FakeContext {
  unsigned gr[16];
  unsigned lsda;
  unsigned regionStart;
};
static void *capturedUnwind;
extern "C" int _Unwind_RaiseException(void *unwind) {
  capturedUnwind = unwind;
  return 5; // _URC_END_OF_STACK: no handler in the fake world
}
extern "C" void _Unwind_Resume(void *) {}
// The personality must step the VRS to the caller before
// returning CONTINUE (EHABI 7.3/7.4); count the steps so the
// checks below can verify every CONTINUE path stepped --
// without it libunwind re-presents the same frame forever
// (the on-device throw wedge).
static int unwindFrameSteps;
extern "C" int __gnu_unwind_frame(void *, void *) {
  ++unwindFrameSteps;
  return 0; // _URC_OK
}
extern "C" unsigned _Unwind_GetLanguageSpecificData(void *context) {
  return static_cast<FakeContext *>(context)->lsda;
}
extern "C" unsigned _Unwind_GetRegionStart(void *context) {
  return static_cast<FakeContext *>(context)->regionStart;
}
extern "C" int _Unwind_VRS_Get(void *context, int, unsigned reg, int,
                               void *value) {
  *static_cast<unsigned *>(value) =
      static_cast<FakeContext *>(context)->gr[reg];
  return 0;
}
extern "C" int _Unwind_VRS_Set(void *context, int, unsigned reg, int,
                               void *value) {
  static_cast<FakeContext *>(context)->gr[reg] =
      *static_cast<unsigned *>(value);
  return 0;
}

// ---- test scaffolding ----
// The real CatchableTypeArray is { int, [N x ptr] } with the
// entries inline (MicrosoftCXXABI::getCatchableTypeArrayType);
// hand-build exactly that layout.  (An earlier version of
// this test built a pointer-to-array, matching a wrong
// runtime struct declaration, and every real throw faulted
// on device while this test passed.)
template <int N> struct FakeCatchableTypeArray {
  int numEntries;
  const CatchableType *entries[N];
  const CatchableTypeArray *get() const {
    return reinterpret_cast<const CatchableTypeArray *>(this);
  }
};
static int failures;
static void check(bool ok, const char *what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what);
    ++failures;
  }
}

struct FakeTypeDescriptor {
  const void *vfptr;
  void *spare;
  char decorated[32];
  explicit FakeTypeDescriptor(const char *name) : vfptr(nullptr), spare(nullptr) {
    std::strncpy(decorated, name, sizeof(decorated) - 1);
    decorated[sizeof(decorated) - 1] = 0;
  }
  const TypeDescriptor *get() const {
    return reinterpret_cast<const TypeDescriptor *>(this);
  }
};

static int cleanupCalls;
static int copyCalls;
static void fakeCleanup(void *) { ++cleanupCalls; }
static void fakeCopyCtor(void *dst, const void *src) {
  ++copyCalls;
  std::memcpy(dst, src, 16);
}

// Throw `object` through the real _CxxThrowException with a
// fake raise that captures the unwind block; the runtime then
// calls terminate(), which longjmps back here.
static void *throwAndCapture(void *object, const ThrowInfo *info) {
  // Reinstalling clears terminate's reentrancy latch, which
  // the handler's longjmp bypassed on the previous capture.
  std::set_terminate(&terminateLongjmp);
  capturedUnwind = nullptr;
  if (setjmp(terminateJump) == 0) {
    _CxxThrowException(object, info);
    check(false, "throw returned without terminate");
  }
  check(capturedUnwind != nullptr, "raise captured unwind block");
  return capturedUnwind;
}

// Hand-built LSDA: one call site [region+0x100, +0x110),
// landing pad at region+0x200, one type-table entry.
struct FakeLsda {
  unsigned char bytes[64];
  unsigned regionStart;
  // actionChain: SLEB pairs (typeIndex, nextOffset) already encoded.
  FakeLsda(const TypeDescriptor *catchType, const unsigned char *actions,
           unsigned actionLength, bool hasAction)
      : regionStart(0x10000) {
    unsigned char *p = bytes;
    *p++ = 0xff; // LPStart: omit (region start)
    *p++ = 0x9b; // TType encoding (non-omit)
    unsigned char *offsetField = p;
    *p++ = 0; // patched below (ULEB, single byte: keep table small)
    *p++ = 0x01; // call-site encoding: uleb128
    unsigned char *csLengthField = p;
    *p++ = 0; // patched below
    unsigned char *callSite = p;
    auto uleb = [&p](unsigned v) {
      do {
        unsigned char b = v & 0x7f;
        v >>= 7;
        *p++ = v ? (b | 0x80) : b;
      } while (v);
    };
    uleb(0x100);              // start
    uleb(0x10);               // length
    uleb(0x200);              // landing pad offset
    uleb(hasAction ? 1 : 0);  // action offset (1-based)
    *csLengthField = static_cast<unsigned char>(p - callSite);
    if (hasAction) {
      std::memcpy(p, actions, actionLength);
      p += actionLength;
    }
    // Type table: one TARGET2 entry below the base.
    while ((reinterpret_cast<uintptr_t>(p) & 3) != 0)
      *p++ = 0;
    unsigned *entry = reinterpret_cast<unsigned *>(p);
    p += 4;
    *offsetField = static_cast<unsigned char>(p - (offsetField + 1));
    *entry = catchType ? static_cast<unsigned>(
                             reinterpret_cast<uintptr_t>(catchType) -
                             reinterpret_cast<uintptr_t>(entry))
                       : 0;
  }
  FakeContext context() const {
    FakeContext ctx{};
    ctx.gr[13] = 0x8000;                    // SP
    ctx.gr[15] = regionStart + 0x100 + 4;   // return address in call site
    ctx.lsda = static_cast<unsigned>(reinterpret_cast<uintptr_t>(bytes));
    ctx.regionStart = regionStart;
    return ctx;
  }
};

enum {
  URC_HANDLER_FOUND = 6,
  URC_INSTALL_CONTEXT = 7,
  URC_CONTINUE_UNWIND = 8
};
enum { US_VIRTUAL = 0, US_STARTING = 1, US_RESUME = 2 };

int main() {
  // E3 registry state starts empty; installing the longjmp
  // handler is what the personality checks below rely on.
  check(std::get_terminate() == nullptr, "no terminate handler initially");
  check(std::get_unexpected() == nullptr, "no unexpected handler initially");
  check(std::get_new_handler() == nullptr, "no new handler initially");
  check(std::set_terminate(&terminateLongjmp) == nullptr,
        "set_terminate returns previous (null)");
  check(std::get_terminate() == &terminateLongjmp,
        "get_terminate returns installed handler");

  static FakeTypeDescriptor intTd(".?AH");
  static FakeTypeDescriptor errorTd(".?AVError@@");
  static FakeTypeDescriptor baseTd(".?AVBase@@");
  static FakeTypeDescriptor rightPtrTd(".?PAVRight@@");
  static FakeTypeDescriptor bothPtrTd(".?PAVBoth@@");

  // ---- scalar throw, matching catch ----
  {
    CatchableType entry{1, intTd.get(), 0, -1, 0, 4, nullptr};
    FakeCatchableTypeArray<1> array{1, {&entry}};
    ThrowInfo info{0, nullptr, nullptr, array.get()};
    int value = 42;
    void *unwind = throwAndCapture(&value, &info);
    check(__uncaught_exceptions() == 1, "uncaught count after throw");

    unsigned char actions[] = {1, 0}; // typeIndex 1, no next
    static FakeLsda lsda(intTd.get(), actions, sizeof(actions), true);
    FakeContext ctx = lsda.context();
    int r = __wince_msvc_personality_v0(US_VIRTUAL, unwind, &ctx);
    check(r == URC_HANDLER_FOUND, "phase1 finds int handler");
    r = __wince_msvc_personality_v0(US_STARTING, unwind, &ctx);
    check(r == URC_INSTALL_CONTEXT, "phase2 installs context");
    check(ctx.gr[0] == static_cast<unsigned>(
                           reinterpret_cast<uintptr_t>(unwind)),
          "r0 is the exception");
    check(ctx.gr[1] == 1, "selector is the type index");
    check(ctx.gr[15] == lsda.regionStart + 0x200, "IP is the landing pad");

    void *adjusted = __wince_msvc_begin_catch(unwind);
    check(*static_cast<int *>(adjusted) == 42, "caught int value");
    check(__uncaught_exceptions() == 0, "uncaught count in handler");
    __wince_msvc_end_catch();
  }

  // ---- non-matching catch, no cleanup: pass through ----
  {
    CatchableType entry{1, intTd.get(), 0, -1, 0, 4, nullptr};
    FakeCatchableTypeArray<1> array{1, {&entry}};
    ThrowInfo info{0, nullptr, nullptr, array.get()};
    int value = 1;
    void *unwind = throwAndCapture(&value, &info);
    unsigned char actions[] = {1, 0};
    static FakeLsda lsda(errorTd.get(), actions, sizeof(actions), true);
    FakeContext ctx = lsda.context();
    check(__wince_msvc_personality_v0(US_VIRTUAL, unwind, &ctx) ==
              URC_CONTINUE_UNWIND,
          "phase1 skips non-matching handler");
    check(__wince_msvc_personality_v0(US_STARTING, unwind, &ctx) ==
              URC_CONTINUE_UNWIND,
          "phase2 skips non-matching handler without cleanup");
    // Drain: begin/end to free it.
    __wince_msvc_begin_catch(unwind);
    __wince_msvc_end_catch();
  }

  // ---- non-matching catch with cleanup action: land, selector 0 ----
  {
    CatchableType entry{1, intTd.get(), 0, -1, 0, 4, nullptr};
    FakeCatchableTypeArray<1> array{1, {&entry}};
    ThrowInfo info{0, nullptr, nullptr, array.get()};
    int value = 1;
    void *unwind = throwAndCapture(&value, &info);
    // (typeIndex 1, next +2) then (typeIndex 0 = cleanup, next 0)
    unsigned char actions[] = {1, 2, 0, 0};
    static FakeLsda lsda(errorTd.get(), actions, sizeof(actions), true);
    FakeContext ctx = lsda.context();
    check(__wince_msvc_personality_v0(US_VIRTUAL, unwind, &ctx) ==
              URC_CONTINUE_UNWIND,
          "phase1: cleanup is not a handler");
    check(__wince_msvc_personality_v0(US_STARTING, unwind, &ctx) ==
              URC_INSTALL_CONTEXT,
          "phase2 lands for cleanup");
    check(ctx.gr[1] == 0, "cleanup selector is 0");
    __wince_msvc_begin_catch(unwind);
    __wince_msvc_end_catch();
  }

  // ---- catch(...) matches; foreign exception does not ----
  {
    CatchableType entry{0, errorTd.get(), 0, -1, 0, 16,
                        reinterpret_cast<void *>(&fakeCopyCtor)};
    FakeCatchableTypeArray<1> array{1, {&entry}};
    ThrowInfo info{0, &fakeCleanup, nullptr, array.get()};
    char object[16] = {7};
    cleanupCalls = 0;
    copyCalls = 0;
    void *unwind = throwAndCapture(object, &info);
    check(copyCalls == 1, "exception object copy-constructed to heap");
    unsigned char actions[] = {1, 0};
    static FakeLsda lsda(nullptr, actions, sizeof(actions), true); // catch(...)
    FakeContext ctx = lsda.context();
    check(__wince_msvc_personality_v0(US_VIRTUAL, unwind, &ctx) ==
              URC_HANDLER_FOUND,
          "catch(...) matches native exception");
    check(__wince_msvc_personality_v0(US_STARTING, unwind, &ctx) ==
              URC_INSTALL_CONTEXT,
          "catch(...) installs context");
    void *adjusted = __wince_msvc_begin_catch(unwind);
    check(static_cast<char *>(adjusted)[0] == 7, "caught object contents");
    __wince_msvc_end_catch();
    check(cleanupCalls == 1, "exception destroyed at end_catch");
  }
  {
    // Same catch(...) LSDA, foreign exception class: cleanups
    // only, never caught.
    CatchableType entry{1, intTd.get(), 0, -1, 0, 4, nullptr};
    FakeCatchableTypeArray<1> array{1, {&entry}};
    ThrowInfo info{0, nullptr, nullptr, array.get()};
    int value = 3;
    void *unwind = throwAndCapture(&value, &info);
    std::memcpy(unwind, "GNUCC++\0", 8); // foreign class
    unsigned char actions[] = {1, 0};
    static FakeLsda lsda(nullptr, actions, sizeof(actions), true);
    FakeContext ctx = lsda.context();
    check(__wince_msvc_personality_v0(US_VIRTUAL, unwind, &ctx) ==
              URC_CONTINUE_UNWIND,
          "foreign exception not caught by catch(...)");
    check(__wince_msvc_personality_v0(US_STARTING, unwind, &ctx) ==
              URC_CONTINUE_UNWIND,
          "foreign exception passes through catch(...) frame");
    std::memcpy(unwind, "WMCEH\0\0\0", 8); // restore for drain
    __wince_msvc_begin_catch(unwind);
    __wince_msvc_end_catch();
  }

  // ---- base adjustment (non-virtual offset) ----
  {
    CatchableType derived{0, errorTd.get(), 0, -1, 0, 16, nullptr};
    CatchableType base{0, baseTd.get(), 8, -1, 0, 8, nullptr};
    FakeCatchableTypeArray<2> array{2, {&derived, &base}};
    ThrowInfo info{0, &fakeCleanup, nullptr, array.get()};
    int object[4] = {10, 11, 12, 13};
    cleanupCalls = 0;
    void *unwind = throwAndCapture(object, &info);
    unsigned char actions[] = {1, 0};
    static FakeLsda lsda(baseTd.get(), actions, sizeof(actions), true);
    FakeContext ctx = lsda.context();
    check(__wince_msvc_personality_v0(US_STARTING, unwind, &ctx) ==
              URC_INSTALL_CONTEXT,
          "base catch installs context");
    void *adjusted = __wince_msvc_begin_catch(unwind);
    check(static_cast<int *>(adjusted)[0] == 12,
          "base subobject adjusted by offset");
    __wince_msvc_end_catch();
    check(cleanupCalls == 1, "base-caught exception destroyed once");
  }

  // ---- pointer exception adjustment ----
  {
    // Size is the pointer size (4 on ARM, 8 on the host).
    CatchableType bothPtr{1, bothPtrTd.get(), 0, -1, 0,
                          static_cast<int>(sizeof(void *)), nullptr};
    CatchableType rightPtr{1, rightPtrTd.get(), 8, -1, 0,
                           static_cast<int>(sizeof(void *)), nullptr};
    FakeCatchableTypeArray<2> array{2, {&bothPtr, &rightPtr}};
    ThrowInfo info{0, nullptr, nullptr, array.get()};
    int pointee[4] = {20, 21, 22, 23};
    void *pointer = pointee;
    void *unwind = throwAndCapture(&pointer, &info);
    unsigned char actions[] = {1, 0};
    static FakeLsda lsda(rightPtrTd.get(), actions, sizeof(actions), true);
    FakeContext ctx = lsda.context();
    check(__wince_msvc_personality_v0(US_STARTING, unwind, &ctx) ==
              URC_INSTALL_CONTEXT,
          "pointer catch installs context");
    void *adjusted = __wince_msvc_begin_catch(unwind);
    void *caughtPointer = *static_cast<void **>(adjusted);
    check(caughtPointer == static_cast<char *>(static_cast<void *>(pointee)) + 8,
          "pointer value adjusted to base subobject");
    __wince_msvc_end_catch();
  }


  // ---- virtual-base adjustment (through vbptr/vbtable) ----
  {
    // Object layout: vbptr at +8 pointing at a vbtable whose
    // entry at byte offset 4 is 16, so the virtual base sits
    // at object + 8 (vbptr) + 16 = object + 24, and the
    // catchable subobject 4 bytes into it: object + 28.
    static FakeTypeDescriptor vbaseTd(".?AVVBase@@");
    CatchableType derived{0, errorTd.get(), 0, -1, 0, 32, nullptr};
    CatchableType vbase{4, vbaseTd.get(), 4, 8, 4, 8, nullptr};
    FakeCatchableTypeArray<2> array{2, {&derived, &vbase}};
    ThrowInfo info{0, &fakeCleanup, nullptr, array.get()};
    static const int vbtable[2] = {0, 16};
    int object[8] = {0};
    *reinterpret_cast<const int **>(reinterpret_cast<char *>(object) + 8) =
        vbtable;
    object[6] = 55; // object + 24: virtual base itself
    object[7] = 99; // object + 28: catchable subobject in it
    cleanupCalls = 0;
    void *unwind = throwAndCapture(object, &info);
    unsigned char actions[] = {1, 0};
    static FakeLsda lsda(vbaseTd.get(), actions, sizeof(actions), true);
    FakeContext ctx = lsda.context();
    check(__wince_msvc_personality_v0(US_STARTING, unwind, &ctx) ==
              URC_INSTALL_CONTEXT,
          "virtual-base catch installs context");
    void *adjusted = __wince_msvc_begin_catch(unwind);
    // adjusted points into the heap copy, so check the value
    // that only sits at the +28 subobject, not the +24 base.
    check(*static_cast<int *>(adjusted) == 99,
          "virtual base located through vbptr and vbtable");
    __wince_msvc_end_catch();
    check(cleanupCalls == 1, "virtual-base-caught exception destroyed once");
  }

  // ---- rethrow reference counting ----
  {
    CatchableType entry{0, errorTd.get(), 0, -1, 0, 16, nullptr};
    FakeCatchableTypeArray<1> array{1, {&entry}};
    ThrowInfo info{0, &fakeCleanup, nullptr, array.get()};
    char object[16] = {9};
    cleanupCalls = 0;
    void *unwind = throwAndCapture(object, &info);
    __wince_msvc_begin_catch(unwind); // outer handler
    // Rethrow: fake raise captures, then terminate longjmps.
    std::set_terminate(&terminateLongjmp);
    capturedUnwind = nullptr;
    if (setjmp(terminateJump) == 0) {
      _CxxThrowException(nullptr, nullptr);
      check(false, "rethrow returned without terminate");
    }
    check(capturedUnwind == unwind, "rethrow raises same exception");
    check(__uncaught_exceptions() == 1, "uncaught count during rethrow");
    // Unwinding leaves the original handler: end_catch runs
    // but must not destroy the in-flight exception.
    __wince_msvc_end_catch();
    check(cleanupCalls == 0, "rethrow survives original end_catch");
    // Next handler takes over the rethrow reference.
    void *adjusted = __wince_msvc_begin_catch(unwind);
    check(static_cast<char *>(adjusted)[0] == 9, "rethrown object intact");
    check(__uncaught_exceptions() == 0, "uncaught count after re-catch");
    __wince_msvc_end_catch();
    check(cleanupCalls == 1, "rethrown exception destroyed exactly once");
  }

  // ---- rethrow with no active exception terminates ----
  {
    std::set_terminate(&terminateLongjmp);
    bool terminated = false;
    if (setjmp(terminateJump) == 0) {
      _CxxThrowException(nullptr, nullptr);
    } else {
      terminated = true;
    }
    check(terminated, "rethrow without handler terminates");
  }


  // ---- E3: handler registries ----
  {
    static int unexpectedRuns;
    unexpectedRuns = 0;
    check(std::set_unexpected(nullptr) == nullptr,
          "set_unexpected returns previous (null)");
    // Default unexpected calls terminate, whose handler
    // longjmps back here.
    std::set_terminate(&terminateLongjmp);
    bool terminated = false;
    if (setjmp(terminateJump) == 0) {
      std::unexpected();
    } else {
      terminated = true;
    }
    check(terminated, "default unexpected reaches terminate handler");
    // Reinstall after the longjmp (clears the reentrancy latch).
    std::set_terminate(&terminateLongjmp);

    static void (*handler)() = []() {
      ++unexpectedRuns;
      std::longjmp(terminateJump, 1);
    };
    check(std::set_unexpected(handler) == nullptr,
          "set_unexpected installs handler");
    check(std::get_unexpected() == handler,
          "get_unexpected returns installed handler");
    if (setjmp(terminateJump) == 0) {
      std::unexpected();
      check(false, "unexpected returned");
    }
    check(unexpectedRuns == 1, "unexpected handler ran");
    check(std::set_unexpected(nullptr) == handler,
          "set_unexpected(nullptr) returns previous handler");
    check(std::get_unexpected() == nullptr,
          "get_unexpected null after restore");

    static void (*newHandler)() = []() {};
    check(std::set_new_handler(newHandler) == nullptr,
          "set_new_handler returns previous (null)");
    check(std::get_new_handler() == newHandler,
          "get_new_handler returns installed handler");
    check(std::set_new_handler(nullptr) == newHandler,
          "set_new_handler(nullptr) returns previous handler");
    check(std::get_new_handler() == nullptr,
          "get_new_handler null after restore");
  }

  // ---- E3: std::exception family ----
  {
    std::exception plain;
    check(std::strcmp(plain.what(), "Unknown exception") == 0,
          "exception default what");
    std::exception custom("custom message");
    std::exception copied = custom;
    check(std::strcmp(copied.what(), "custom message") == 0 &&
              copied.what() != custom.what(),
          "exception message copied, not shared");
    std::exception assigned;
    assigned = custom;
    check(std::strcmp(assigned.what(), "custom message") == 0,
          "exception assignment copies message");
    std::bad_alloc badAlloc;
    std::bad_cast badCast;
    std::bad_typeid badTypeid;
    check(std::strcmp(badAlloc.what(), "bad allocation") == 0,
          "bad_alloc what");
    check(std::strcmp(badCast.what(), "bad cast") == 0, "bad_cast what");
    check(std::strcmp(badTypeid.what(), "bad typeid") == 0,
          "bad_typeid what");
    const std::exception &base = badCast;
    check(std::strcmp(base.what(), "bad cast") == 0,
          "what through exception base");
  }

  // ---- E3: throw helpers throw their own type ----
  {
    struct Helper {
      void (*throwFn)();
      const char *name;
    };
    const Helper helpers[] = {
        {reinterpret_cast<void (*)()>(&__wince_msvc_throw_bad_alloc),
         "bad_alloc"},
        {reinterpret_cast<void (*)()>(&__wince_msvc_throw_bad_cast),
         "bad_cast"},
        {reinterpret_cast<void (*)()>(&__wince_msvc_throw_bad_typeid),
         "bad_typeid"},
    };
    for (const Helper &helper : helpers) {
      thrownName = nullptr;
      if (setjmp(terminateJump) == 0) {
        helper.throwFn();
        check(false, "throw helper returned");
      }
      check(thrownName && std::strstr(thrownName, helper.name),
            "throw helper throws its own type");
    }
  }

  // ---- E3: terminate paths that must abort (forked) ----
  {
    auto expectAbort = [](void (*childFn)(), const char *what) {
      std::fflush(stdout);
      pid_t pid = fork();
      if (pid == 0) {
        childFn();
        _exit(42); // reached only if terminate returned
      }
      int status = 0;
      waitpid(pid, &status, 0);
      check(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT, what);
    };
    expectAbort(
        []() {
          std::set_terminate(nullptr);
          std::terminate();
        },
        "default terminate aborts");
    expectAbort(
        []() {
          std::set_terminate([]() {});
          std::terminate();
        },
        "terminate handler returning aborts");
    expectAbort(
        []() {
          std::set_terminate([]() { std::terminate(); });
          std::terminate();
        },
        "terminate handler reentering aborts");
    expectAbort(
        []() {
          std::set_terminate(nullptr);
          std::set_unexpected([]() {});
          std::unexpected();
        },
        "unexpected handler returning terminates");
  }

  // Every CONTINUE above must have stepped the frame (the
  // non-matching, foreign and cleanup-resume paths all go
  // through __gnu_unwind_frame); zero steps is the on-device
  // infinite-loop wedge.
  check(unwindFrameSteps > 0, "CONTINUE paths step the frame");

  if (failures) {
    std::printf("msvc-eh-host: %d failure(s)\n", failures);
    return 1;
  }
  std::printf("msvc-eh-host: OK\n");
  return 0;
}
