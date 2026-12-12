//===-- ehabi_run.cpp - Phase 1d throw/catch self-check -------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// First program that actually throws and catches on WinCE: real
// libunwind (Phase 1d-4, ARM EHABI baremetal) + minimal libc++abi
// (Phase 1d-5) + crt0/libc-min, instead of the personality/__cxa_*
// stubs the static EHABI smoke (ehabi_cxx.cpp) links against.  The
// temporary crt/ehabi_personality_stub.c must NOT be on this link
// line; __aeabi_unwind_cpp_pr0/1/2 come from libunwind.
//
// Self-checks, verdict written to \Storage Card\RESULT-EHABI.TXT
// (no console on WinCE; same result-file mechanism as hello.c):
//
//   * throw/catch of int and of a user type, catch by const ref,
//     exception-object destruction after the handler.
//   * catch(...) and type-mismatch pass-through (inner handler for
//     the wrong type must not catch).
//   * derived-to-base catch (RTTI adjustment through libc++abi).
//   * destructor order while unwinding several frames, including a
//     template (COMDAT) frame.
//   * exception crossing a C frame (ehabi_run_c.c; the C TU is built
//     with -funwind-tables so it has an .exidx entry).
//   * rethrow and nested try.
//   * noexcept: noexcept operator, and a noexcept function that
//     catches internally.  A noexcept *violation* terminates the
//     process, so it is only built with
//     -DEHABI_RUN_NOEXCEPT_VIOLATION for a separate run whose
//     expected outcome is: BEGIN line present, no DONE line, process
//     aborted.  Same for -DEHABI_RUN_UNCAUGHT (uncaught exception).
//   * _Unwind_Backtrace walks at least the local frames.
//
// The last line is authoritative:
//   EHABI DONE pass=<0|1> fail_mask=0x<hex>
// A missing file or missing DONE line is a failure (the unwinder,
// personality, or terminate path did not behave).  See
// build-ehabi-run.sh for the link line.
//
// Deliberately no libc++ headers, no operator new, no function-local
// statics and no global constructors: this sample must only need
// libunwind + the exception core of libc++abi + libc-min.
//
//===----------------------------------------------------------------------===//

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Minimal _Unwind declarations (libunwind/include/unwind.h is the
// real header; declaring the two entry points here keeps the sample
// buildable before the sysroot installs libunwind headers).
struct _Unwind_Context;
typedef int _Unwind_Reason_Code;
extern "C" _Unwind_Reason_Code
_Unwind_Backtrace(_Unwind_Reason_Code (*trace_fn)(_Unwind_Context *, void *),
                  void *trace_argument);
extern "C" uintptr_t _Unwind_GetIP(_Unwind_Context *context);

// Defined in ehabi_run_c.c: calls cb(arg) from a plain C frame and
// returns its result; used to prove exceptions cross C frames.
extern "C" int ehabi_c_call(int (*cb)(int), int arg);
extern "C" int ehabi_c_leaf(int x);

static const char result_path[] = "\\Storage Card\\RESULT-EHABI.TXT";

enum {
  CHK_INT = 1u << 0,
  CHK_USER_TYPE = 1u << 1,
  CHK_CATCH_ALL = 1u << 2,
  CHK_MISMATCH = 1u << 3,
  CHK_BASE = 1u << 4,
  CHK_DTOR_ORDER = 1u << 5,
  CHK_C_FRAME = 1u << 6,
  CHK_RETHROW = 1u << 7,
  CHK_NOEXCEPT = 1u << 8,
  CHK_BACKTRACE = 1u << 9,
  CHK_FILE = 1u << 10,
};

static unsigned fail_mask;
static volatile int sink;

// Destructor-order log: guards append their id on destruction.
static char dtor_log[32];
static int dtor_len;
static void dtor_reset() {
  dtor_len = 0;
  dtor_log[0] = '\0';
}
static void dtor_push(char id) {
  if (dtor_len < (int)sizeof(dtor_log) - 1) {
    dtor_log[dtor_len++] = id;
    dtor_log[dtor_len] = '\0';
  }
}

struct Guard {
  char id;
  explicit Guard(char i) : id(i) {}
  ~Guard() { dtor_push(id); }
};

struct UserError {
  int code;
  explicit UserError(int c) : code(c) {}
  ~UserError() { dtor_push('E'); }
};

struct BaseError {
  int code;
  explicit BaseError(int c) : code(c) {}
  virtual ~BaseError() {}
};
struct DerivedError : BaseError {
  explicit DerivedError(int c) : BaseError(c) {}
};

__attribute__((noinline)) static int throw_int(int x) {
  Guard g('a');
  if (x < 0)
    throw x;
  return x;
}

__attribute__((noinline)) static int throw_user(int x) {
  Guard g('b');
  throw UserError(x);
}

template <typename T> __attribute__((noinline)) static T tmpl_throw(T x) {
  Guard g('t');
  if (x < 0)
    throw (int)x;
  return x + 1;
}

__attribute__((noinline)) static int deep_throw(int depth) {
  Guard g((char)('0' + depth));
  if (depth == 0)
    throw 7;
  return deep_throw(depth - 1);
}

__attribute__((noinline)) static int c_callback(int x) {
  Guard g('c');
  if (x < 0)
    throw x;
  return x * 2;
}

__attribute__((noinline)) static int rethrower(int x) {
  try {
    return throw_int(x);
  } catch (int e) {
    sink = e;
    throw;
  }
}

__attribute__((noinline)) static int noexcept_catcher(int x) noexcept {
  try {
    return throw_int(x);
  } catch (...) {
    return -99;
  }
}

static _Unwind_Reason_Code trace_cb(_Unwind_Context *ctx, void *arg) {
  int *count = (int *)arg;
  // Safety valve only: a correct walk stops at the first frame
  // outside this image (the coredll/loader frame below
  // mainCRTStartup) after a handful of frames.  If the unwinder
  // ever loops instead, stop the walk here so the run reports a
  // failure (depth check in main) instead of wedging the device;
  // the termination condition itself lives in libunwind.
  if (*count >= 64)
    return 1; // not _URC_NO_REASON: stop walking
  if (_Unwind_GetIP(ctx) != 0)
    ++*count;
  return 0; // _URC_NO_REASON: keep walking
}

__attribute__((noinline)) static int backtrace_depth() {
  int count = 0;
  _Unwind_Backtrace(trace_cb, &count);
  return count;
}

int main() {
  FILE *f = fopen(result_path, "w");
  if (f == NULL)
    return 2; // cannot report; judged as FAIL (no result file)
  fprintf(f, "EHABI BEGIN\n");
  fflush(f);

#if defined(EHABI_RUN_NOEXCEPT_VIOLATION)
  // Expected: std::terminate -> abort.  No DONE line is written.
  fprintf(f, "EHABI NOEXCEPT-VIOLATION BEGIN\n");
  fflush(f);
  fclose(f);
  struct Violator {
    static int go() noexcept { throw 1; }
  };
  return Violator::go();
#elif defined(EHABI_RUN_UNCAUGHT)
  // Expected: std::terminate -> abort.  No DONE line is written.
  fprintf(f, "EHABI UNCAUGHT BEGIN\n");
  fflush(f);
  fclose(f);
  throw 1;
#endif

  // --- throw/catch int, guard destroyed during unwind -------------
  dtor_reset();
  try {
    sink = throw_int(-42);
    fail_mask |= CHK_INT;
  } catch (int e) {
    if (e != -42)
      fail_mask |= CHK_INT;
  } catch (...) {
    fail_mask |= CHK_INT;
  }
  if (strcmp(dtor_log, "a") != 0)
    fail_mask |= CHK_INT;
  fprintf(f, "step 1 done fail=0x%x\n", fail_mask); fflush(f);

  // --- user type, catch by const ref, exception object dtor -------
  dtor_reset();
  try {
    sink = throw_user(1234);
    fail_mask |= CHK_USER_TYPE;
  } catch (const UserError &e) {
    if (e.code != 1234)
      fail_mask |= CHK_USER_TYPE;
    // Exception object is still alive inside the handler.
    if (strcmp(dtor_log, "b") != 0)
      fail_mask |= CHK_USER_TYPE;
  } catch (...) {
    fail_mask |= CHK_USER_TYPE;
  }
  // ... and destroyed when the handler exits.
  if (strcmp(dtor_log, "bE") != 0)
    fail_mask |= CHK_USER_TYPE;
  fprintf(f, "step 2 done fail=0x%x\n", fail_mask); fflush(f);

  // --- catch(...) ---------------------------------------------------
  try {
    throw UserError(5);
  } catch (int) {
    fail_mask |= CHK_CATCH_ALL;
  } catch (...) {
    // expected
  }
  fprintf(f, "step 3 done fail=0x%x\n", fail_mask); fflush(f);

  // --- type mismatch passes through the inner handler -------------
  try {
    try {
      sink = throw_int(-1);
      fail_mask |= CHK_MISMATCH;
    } catch (double) {
      fail_mask |= CHK_MISMATCH;
    }
    fail_mask |= CHK_MISMATCH; // inner try must not return normally
  } catch (int e) {
    if (e != -1)
      fail_mask |= CHK_MISMATCH;
  }
  fprintf(f, "step 4 done fail=0x%x\n", fail_mask); fflush(f);

  // --- derived caught as base --------------------------------------
  try {
    throw DerivedError(77);
  } catch (const BaseError &e) {
    if (e.code != 77)
      fail_mask |= CHK_BASE;
  } catch (...) {
    fail_mask |= CHK_BASE;
  }
  fprintf(f, "step 5 done fail=0x%x\n", fail_mask); fflush(f);

  // --- destructor order over several frames (+ template frame) ----
  dtor_reset();
  try {
    sink = deep_throw(3); // guards 3,2,1,0 -> destroyed 0,1,2,3
    fail_mask |= CHK_DTOR_ORDER;
  } catch (int e) {
    if (e != 7)
      fail_mask |= CHK_DTOR_ORDER;
  }
  if (strcmp(dtor_log, "0123") != 0)
    fail_mask |= CHK_DTOR_ORDER;

  dtor_reset();
  try {
    sink = tmpl_throw<int>(-3);
    fail_mask |= CHK_DTOR_ORDER;
  } catch (int e) {
    if (e != -3)
      fail_mask |= CHK_DTOR_ORDER;
  }
  if (strcmp(dtor_log, "t") != 0)
    fail_mask |= CHK_DTOR_ORDER;
  fprintf(f, "step 6 done fail=0x%x\n", fail_mask); fflush(f);

  // --- exception crossing a C frame --------------------------------
  // Normal call first: c_callback's Guard is destroyed on the normal
  // return path, so the log holds one 'c' after this call alone.
  // (An earlier version reset the log only once for both calls and
  // then expected "c" after the throw as well, which can never hold:
  // the two calls append 'c' each, giving "cc".  That sample bug,
  // not the C-frame unwind, was the step 7 failure in the first
  // QEMU run.)
  dtor_reset();
  if (ehabi_c_call(c_callback, 21) != 42 || ehabi_c_leaf(1) != 2)
    fail_mask |= CHK_C_FRAME;
  if (strcmp(dtor_log, "c") != 0)
    fail_mask |= CHK_C_FRAME;
  fprintf(f, "step 7a done fail=0x%x dtor=%s\n", fail_mask, dtor_log);
  fflush(f);
  // Throwing call: the exception must unwind through the C frame
  // (ehabi_c_call) and destroy c_callback's Guard on the way out.
  dtor_reset();
  try {
    sink = ehabi_c_call(c_callback, -9);
    fail_mask |= CHK_C_FRAME;
  } catch (int e) {
    if (e != -9)
      fail_mask |= CHK_C_FRAME;
  } catch (...) {
    fail_mask |= CHK_C_FRAME;
  }
  if (strcmp(dtor_log, "c") != 0)
    fail_mask |= CHK_C_FRAME;
  fprintf(f, "step 7 done fail=0x%x dtor=%s\n", fail_mask, dtor_log);
  fflush(f);

  // --- rethrow -------------------------------------------------------
  try {
    sink = rethrower(-5);
    fail_mask |= CHK_RETHROW;
  } catch (int e) {
    if (e != -5)
      fail_mask |= CHK_RETHROW;
  }
  fprintf(f, "step 8 done fail=0x%x\n", fail_mask); fflush(f);

  // --- noexcept ------------------------------------------------------
  if (!noexcept(noexcept_catcher(1)))
    fail_mask |= CHK_NOEXCEPT;
  if (noexcept_catcher(3) != 3 || noexcept_catcher(-3) != -99)
    fail_mask |= CHK_NOEXCEPT;
  fprintf(f, "step 9 done fail=0x%x\n", fail_mask); fflush(f);

  // --- _Unwind_Backtrace ---------------------------------------------
  // At least backtrace_depth + main + crt frames must be walkable;
  // the walk stops at the first frame without unwind info (coredll),
  // which is expected and not a failure.  An implausibly large depth
  // means the walk did not stop at the image boundary (see the
  // safety valve in trace_cb) and is a failure, not a pass.
  fprintf(f, "step 10 begin\n"); fflush(f);
  int depth = backtrace_depth();
  if (depth < 2 || depth > 32)
    fail_mask |= CHK_BACKTRACE;

  fprintf(f, "step last done fail=0x%x\n", fail_mask); fflush(f);
  int write_ok = 1;
  write_ok &= fprintf(f, "backtrace_depth=%d\n", depth) > 0;
  write_ok &= fprintf(f, "fail_mask=0x%x\n", fail_mask) > 0;
  write_ok &=
      fprintf(f, "EHABI DONE pass=%d fail_mask=0x%x\n",
              fail_mask == 0 ? 1 : 0, fail_mask) > 0;
  if (fflush(f) != 0)
    write_ok = 0;
  if (fclose(f) != 0)
    write_ok = 0;
  if (!write_ok)
    return 3;
  return fail_mask == 0 ? 0 : 1;
}
