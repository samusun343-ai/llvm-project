//===-- msvc_eh_host_test.cpp - host fake check of the EH runtime -*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Stages E1/E2 of design/msvc-eh-rtti.md.  The ARM binary cannot
// run in CI (QEMU measurement is deferred), so this host test
// links the real runtime TU (wince-sysroot/crt/msvc_eh.cpp,
// compiled for the host with -fno-exceptions) against fake
// _Unwind_* entry points and drives the personality directly
// with hand-built LSDA tables: handler match by decorated
// name, catch(...), cleanup-only landing, non-match, foreign
// exception pass-through, base/pointer adjustment, and the
// begin/end-catch + rethrow reference counting, and (E2)
// virtual-base adjustment through the vbptr/vbtable.  It verifies
// the runtime logic, not ARM code generation; the ARM side is
// covered by build-msvc-eh.sh (compile + link + PE checks).
//
//===----------------------------------------------------------------------===//

#include "msvc_eh_internal.h"

#include <csetjmp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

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

// terminate() under its Microsoft-ABI name: the runtime calls
// it on uncaught/rethrow-without-handler.  Longjmp back to the
// test instead of aborting.
static std::jmp_buf terminateJump;
void terminate() { std::longjmp(terminateJump, 1); }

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
  static FakeTypeDescriptor intTd(".?AH");
  static FakeTypeDescriptor errorTd(".?AVError@@");
  static FakeTypeDescriptor baseTd(".?AVBase@@");
  static FakeTypeDescriptor rightPtrTd(".?PAVRight@@");
  static FakeTypeDescriptor bothPtrTd(".?PAVBoth@@");

  // ---- scalar throw, matching catch ----
  {
    CatchableType entry{1, intTd.get(), 0, -1, 0, 4, nullptr};
    const CatchableType *entries[] = {&entry};
    CatchableTypeArray array{1, entries};
    ThrowInfo info{0, nullptr, nullptr, &array};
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
    const CatchableType *entries[] = {&entry};
    CatchableTypeArray array{1, entries};
    ThrowInfo info{0, nullptr, nullptr, &array};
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
    const CatchableType *entries[] = {&entry};
    CatchableTypeArray array{1, entries};
    ThrowInfo info{0, nullptr, nullptr, &array};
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
    const CatchableType *entries[] = {&entry};
    CatchableTypeArray array{1, entries};
    ThrowInfo info{0, &fakeCleanup, nullptr, &array};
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
    const CatchableType *entries[] = {&entry};
    CatchableTypeArray array{1, entries};
    ThrowInfo info{0, nullptr, nullptr, &array};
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
    const CatchableType *entries[] = {&derived, &base};
    CatchableTypeArray array{2, entries};
    ThrowInfo info{0, &fakeCleanup, nullptr, &array};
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
    const CatchableType *entries[] = {&bothPtr, &rightPtr};
    CatchableTypeArray array{2, entries};
    ThrowInfo info{0, nullptr, nullptr, &array};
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
    const CatchableType *entries[] = {&derived, &vbase};
    CatchableTypeArray array{2, entries};
    ThrowInfo info{0, &fakeCleanup, nullptr, &array};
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
    const CatchableType *entries[] = {&entry};
    CatchableTypeArray array{1, entries};
    ThrowInfo info{0, &fakeCleanup, nullptr, &array};
    char object[16] = {9};
    cleanupCalls = 0;
    void *unwind = throwAndCapture(object, &info);
    __wince_msvc_begin_catch(unwind); // outer handler
    // Rethrow: fake raise captures, then terminate longjmps.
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
    bool terminated = false;
    if (setjmp(terminateJump) == 0) {
      _CxxThrowException(nullptr, nullptr);
    } else {
      terminated = true;
    }
    check(terminated, "rethrow without handler terminates");
  }

  if (failures) {
    std::printf("msvc-eh-host: %d failure(s)\n", failures);
    return 1;
  }
  std::printf("msvc-eh-host: OK\n");
  return 0;
}
