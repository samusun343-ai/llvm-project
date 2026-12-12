//===-- mixed_run.cpp - ARM/Thumb mixed-mode self-check -------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// One source file, two translation units, one executable:
//
//   * MIXED_ARM_TU   compiled for the WinCE default (ARM mode);
//     contains main(), so the PE entry point stays even and
//     check_pe.py's ARM-entry assertion holds.
//   * MIXED_THUMB_TU compiled with -mthumb (Thumb-1 on ARMv5TE).
//
// See build-mixed-run.sh for the exact compile/link lines and
// design/mixed.md for the design (symbol-value LSB mode encoding,
// BL/BLX rewriting, interworking veneers, exidx FnStart LSB).
//
// Self-checks, verdict written to \Storage Card\RESULT-MIXED.TXT
// (no console on WinCE; same result-file mechanism as hello.c and
// ehabi_run.cpp).  The last line is authoritative:
//
//   MIXED DONE pass=<0|1> fail_mask=0x<hex>
//
// A missing file or missing DONE line is a failure -- in
// particular, if the Thumb global constructor below is reached
// through the .CRT$XCU initializer table without its LSB, the
// process dies before main() and no result file appears at all.
//
// Checks:
//   * direct calls ARM->Thumb and Thumb->ARM (BL/BLX rewriting),
//     including a conditional call and a tail-position call from
//     ARM to Thumb (predicated BL / tail B need the linker's
//     interworking veneer; at -O1 either form may be emitted).
//   * function pointer values: Thumb pointers odd, ARM pointers
//     even, identical across TUs, in .data and .rdata tables,
//     called through the tables.
//   * virtual functions: Thumb and ARM subclasses created through
//     factories, virtual call + virtual destructor across modes,
//     and the vtable entries themselves carry the right LSB.
//   * callbacks: qsort (ARM libc) with a Thumb comparator, qsort
//     called from Thumb with an ARM comparator, std::sort and
//     std::function holding a Thumb function (ARM libc++ frames
//     calling into Thumb).
//   * exceptions: Thumb throw caught in ARM (Thumb frame guard
//     destroyed while unwinding), ARM throw caught in Thumb
//     (Thumb landing pad), Thumb-internal throw/catch.
//   * Thumb global constructor (.CRT$XCU initializer pointer LSB)
//     and Thumb function-local static (guard + initializer).
//   * coredll from Thumb: dllimport call (indirect, IAT LSB) and
//     a plain import call (direct Thumb BL to the ARM import
//     thunk, rewritten to BLX by the linker).
//
//===----------------------------------------------------------------------===//

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

// ---- shared declarations (both TUs) -----------------------------------

struct MixedError {
  int code;
};

struct Shape {
  virtual ~Shape();
  virtual int kind() const = 0;
  virtual int compute(int x) const = 0;
};

// Destructor-order log, defined in the ARM TU.
extern "C" char mixed_dtor_log[32];
extern "C" int mixed_dtor_len;
extern "C" void mixed_dtor_push(char id);
extern "C" void mixed_dtor_reset(void);

struct Guard {
  char id;
  explicit Guard(char i) : id(i) {}
  ~Guard() { mixed_dtor_push(id); }
};

// ARM TU exports.
extern "C" int arm_add(int x);
extern "C" int arm_thrower(int x);
extern "C" int arm_compare(const void *a, const void *b);
Shape *make_arm_shape();

// Thumb TU exports.
extern "C" int thumb_add(int x);
extern "C" int thumb_call_arm(int x);
extern "C" int thumb_thrower(int x);
extern "C" int thumb_catcher(int x);
extern "C" int thumb_internal_catch(int x);
extern "C" int thumb_compare(const void *a, const void *b);
extern "C" int thumb_qsort_with_arm_compare(int *values, int count);
extern "C" int thumb_local_static(void);
extern "C" int thumb_coredll_check(void);
extern "C" uintptr_t thumb_add_addr(void);
extern "C" int thumb_global_ran;
bool thumb_less(int a, int b);
Shape *make_thumb_shape();

#if defined(MIXED_THUMB_TU)
// ============================ Thumb TU =================================
// Compiled with -mthumb.  Everything defined here is Thumb-1 code;
// its function symbols carry the mode in their value LSB.

extern "C" __attribute__((noinline)) int thumb_add(int x) { return x + 1000; }

extern "C" __attribute__((noinline)) int thumb_call_arm(int x) {
  // Direct Thumb->ARM call.  Not in tail position on purpose: a
  // Thumb tail branch (tB) to an external ARM function has no COFF
  // relocation form yet, so do not let the optimiser create one.
  int r = arm_add(x);
  return r + 1;
}

extern "C" __attribute__((noinline)) int thumb_thrower(int x) {
  Guard g('t');
  if (x < 0)
    throw MixedError{x};
  return x;
}

extern "C" __attribute__((noinline)) int thumb_catcher(int x) {
  // ARM throw, Thumb landing pad: the exidx entry for this
  // function must decode to an odd address or the handler resumes
  // in ARM mode.
  try {
    return arm_thrower(x);
  } catch (const MixedError &e) {
    return e.code;
  }
}

extern "C" __attribute__((noinline)) int thumb_internal_catch(int x) {
  try {
    Guard g('i');
    if (x < 0)
      throw MixedError{x};
    return x;
  } catch (const MixedError &e) {
    return e.code;
  }
}

extern "C" __attribute__((noinline)) int thumb_compare(const void *a,
                                                        const void *b) {
  int x = *(const int *)a;
  int y = *(const int *)b;
  return (x > y) - (x < y);
}

__attribute__((noinline)) bool thumb_less(int a, int b) { return a < b; }

extern "C" __attribute__((noinline)) int
thumb_qsort_with_arm_compare(int *values, int count) {
  // Thumb code registers an ARM callback with ARM libc qsort.
  qsort(values, (size_t)count, sizeof(int), arm_compare);
  return values[0];
}

extern "C" int thumb_global_ran = 0;
namespace {
struct ThumbGlobal {
  ThumbGlobal() { thumb_global_ran = 42; }
};
// The .CRT$XCU entry for this constructor's initializer wrapper
// is a Thumb function pointer stored in a table; without the LSB
// crt0 calls it in ARM mode and the process never reaches main.
ThumbGlobal thumb_global;
} // namespace

extern "C" __attribute__((noinline)) int thumb_local_static(void) {
  static int value = 7;
  return ++value;
}

extern "C" __attribute__((noinline)) uintptr_t thumb_add_addr(void) {
  return (uintptr_t)&thumb_add;
}

// coredll from Thumb, both import forms.  GetTickCount is
// dllimport (load __imp_ slot, blx register: the IAT value's LSB
// selects the mode).  Sleep is a plain import, so the call is a
// direct Thumb BL to the ARM import thunk, which the linker must
// rewrite to BLX.  Ordinals are in wince-sysroot/coredll.def.
extern "C" __declspec(dllimport) unsigned long GetTickCount(void);
extern "C" void Sleep(unsigned long milliseconds);

extern "C" __attribute__((noinline)) int thumb_coredll_check(void) {
  unsigned long t0 = GetTickCount();
  Sleep(1);
  unsigned long t1 = GetTickCount();
  return t1 >= t0 ? 1 : 0;
}

namespace {
struct ThumbShape : Shape {
  ~ThumbShape() override { mixed_dtor_push('S'); }
  int kind() const override { return 2; }
  int compute(int x) const override { return x + 200; }
};
} // namespace

__attribute__((noinline)) Shape *make_thumb_shape() {
  return new ThumbShape();
}

#elif defined(MIXED_ARM_TU)
// ============================= ARM TU ==================================
// Compiled for the WinCE default (ARM mode); contains main().

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>

extern "C" char mixed_dtor_log[32] = {0};
extern "C" int mixed_dtor_len = 0;
extern "C" void mixed_dtor_push(char id) {
  if (mixed_dtor_len < (int)sizeof(mixed_dtor_log) - 1) {
    mixed_dtor_log[mixed_dtor_len++] = id;
    mixed_dtor_log[mixed_dtor_len] = '\0';
  }
}
extern "C" void mixed_dtor_reset(void) {
  mixed_dtor_len = 0;
  mixed_dtor_log[0] = '\0';
}

Shape::~Shape() {}

extern "C" __attribute__((noinline)) int arm_add(int x) { return x + 10; }

extern "C" __attribute__((noinline)) int arm_thrower(int x) {
  Guard g('a');
  if (x < 0)
    throw MixedError{x};
  return x;
}

extern "C" __attribute__((noinline)) int arm_compare(const void *a,
                                                      const void *b) {
  int x = *(const int *)a;
  int y = *(const int *)b;
  return (x > y) - (x < y);
}

namespace {
struct ArmShape : Shape {
  ~ArmShape() override { mixed_dtor_push('A'); }
  int kind() const override { return 1; }
  int compute(int x) const override { return x + 100; }
};
} // namespace

__attribute__((noinline)) Shape *make_arm_shape() { return new ArmShape(); }

// Conditional and tail-position ARM->Thumb calls.  Depending on
// optimisation these become a predicated BL or a tail B, neither
// of which can be rewritten to BLX in place; the linker must
// redirect them through an interworking veneer.  A plain BL
// (branch over the call) is also acceptable and is rewritten.
__attribute__((noinline)) static int arm_cond_call_thumb(bool cond, int x) {
  if (cond)
    return thumb_add(x);
  return x;
}
__attribute__((noinline)) static int arm_tail_call_thumb(int x) {
  return thumb_add(x);
}

static const char result_path[] = "\\Storage Card\\RESULT-MIXED.TXT";

enum {
  CHK_DIRECT_ARM_TO_THUMB = 1u << 0,
  CHK_DIRECT_THUMB_TO_ARM = 1u << 1,
  CHK_PTR_LSB = 1u << 2,
  CHK_VIRTUAL = 1u << 3,
  CHK_CALLBACK = 1u << 4,
  CHK_STD_FUNCTION = 1u << 5,
  CHK_EXC_THUMB_TO_ARM = 1u << 6,
  CHK_EXC_ARM_TO_THUMB = 1u << 7,
  CHK_EXC_THUMB_INTERNAL = 1u << 8,
  CHK_GLOBAL_CTOR = 1u << 9,
  CHK_COREDLL_THUMB = 1u << 10,
  CHK_COND_TAIL = 1u << 11,
};

static unsigned fail_mask;
static volatile int sink;

// Function pointer tables: .data (writable) and .rdata (const).
// The stored values must carry the mode LSB.
static int (*data_table[2])(int) = {arm_add, thumb_add};
static int (*const rdata_table[2])(int) = {thumb_add, arm_add};

int main() {
  FILE *f = fopen(result_path, "w");
  if (f == NULL)
    return 2; // cannot report; judged as FAIL (no result file)
  fprintf(f, "MIXED BEGIN\n");
  fflush(f);

  // --- direct calls, both directions -------------------------------
  if (thumb_add(1) != 1001)
    fail_mask |= CHK_DIRECT_ARM_TO_THUMB;
  if (thumb_call_arm(1) != 12) // arm_add(1) + 1
    fail_mask |= CHK_DIRECT_THUMB_TO_ARM;
  fprintf(f, "step direct done fail=0x%x\n", fail_mask);
  fflush(f);

  // --- conditional / tail ARM->Thumb -------------------------------
  if (arm_cond_call_thumb(true, 2) != 1002 ||
      arm_cond_call_thumb(false, 2) != 2 || arm_tail_call_thumb(3) != 1003)
    fail_mask |= CHK_COND_TAIL;

  // --- function pointer LSB, identity, tables ----------------------
  if (((uintptr_t)&thumb_add & 1u) == 0 || ((uintptr_t)&arm_add & 1u) != 0)
    fail_mask |= CHK_PTR_LSB;
  if (thumb_add_addr() != (uintptr_t)&thumb_add)
    fail_mask |= CHK_PTR_LSB;
  if (((uintptr_t)data_table[0] & 1u) != 0 ||
      ((uintptr_t)data_table[1] & 1u) == 0 ||
      ((uintptr_t)rdata_table[0] & 1u) == 0 ||
      ((uintptr_t)rdata_table[1] & 1u) != 0)
    fail_mask |= CHK_PTR_LSB;
  if (data_table[0](1) != 11 || data_table[1](1) != 1001 ||
      rdata_table[0](2) != 1002 || rdata_table[1](2) != 12)
    fail_mask |= CHK_PTR_LSB;
  fprintf(f, "step ptr done fail=0x%x thumb=%p arm=%p\n", fail_mask,
          (void *)&thumb_add, (void *)&arm_add);
  fflush(f);

  // --- virtual functions across modes ------------------------------
  mixed_dtor_reset();
  {
    Shape *thumb_shape = make_thumb_shape();
    Shape *arm_shape = make_arm_shape();
    if (thumb_shape->kind() != 2 || thumb_shape->compute(1) != 201 ||
        arm_shape->kind() != 1 || arm_shape->compute(1) != 101)
      fail_mask |= CHK_VIRTUAL;
    // Vtable entries themselves: destructor pair, kind, compute.
    // Thumb entries must be odd, ARM entries even.
    uintptr_t *thumb_vtbl = *(uintptr_t **)thumb_shape;
    uintptr_t *arm_vtbl = *(uintptr_t **)arm_shape;
    for (int i = 0; i < 4; ++i) {
      if ((thumb_vtbl[i] & 1u) == 0 || (arm_vtbl[i] & 1u) != 0)
        fail_mask |= CHK_VIRTUAL;
    }
    delete thumb_shape; // Thumb deleting destructor
    delete arm_shape;
  }
  if (strcmp(mixed_dtor_log, "SA") != 0)
    fail_mask |= CHK_VIRTUAL;
  fprintf(f, "step virtual done fail=0x%x dtor=%s\n", fail_mask,
          mixed_dtor_log);
  fflush(f);

  // --- callbacks: qsort both ways, std::sort -----------------------
  {
    int values[] = {5, 3, 8, 1, 9, 2, 7};
    qsort(values, 7, sizeof(int), thumb_compare);
    for (int i = 1; i < 7; ++i)
      if (values[i - 1] > values[i])
        fail_mask |= CHK_CALLBACK;

    int values2[] = {4, 6, 0, 3};
    if (thumb_qsort_with_arm_compare(values2, 4) != 0 || values2[3] != 6)
      fail_mask |= CHK_CALLBACK;

    int values3[] = {9, 1, 4, 2};
    std::sort(values3, values3 + 4, thumb_less);
    if (values3[0] != 1 || values3[3] != 9)
      fail_mask |= CHK_CALLBACK;
  }
  fprintf(f, "step callback done fail=0x%x\n", fail_mask);
  fflush(f);

  // --- std::function holding Thumb / ARM functions -----------------
  {
    std::function<int(int)> fn = thumb_add;
    if (!fn || fn(5) != 1005)
      fail_mask |= CHK_STD_FUNCTION;
    fn = arm_add;
    if (!fn || fn(5) != 15)
      fail_mask |= CHK_STD_FUNCTION;
  }

  // --- exceptions across modes -------------------------------------
  mixed_dtor_reset();
  try {
    sink = thumb_thrower(-42);
    fail_mask |= CHK_EXC_THUMB_TO_ARM;
  } catch (const MixedError &e) {
    if (e.code != -42)
      fail_mask |= CHK_EXC_THUMB_TO_ARM;
  } catch (...) {
    fail_mask |= CHK_EXC_THUMB_TO_ARM;
  }
  if (strcmp(mixed_dtor_log, "t") != 0)
    fail_mask |= CHK_EXC_THUMB_TO_ARM;
  fprintf(f, "step exc thumb->arm done fail=0x%x dtor=%s\n", fail_mask,
          mixed_dtor_log);
  fflush(f);

  // The Guard in arm_thrower/thumb_internal_catch is destroyed on
  // the normal-return path too, so the positive call appends the
  // same dtor log entry as the throwing call.  Reset between the
  // two calls and check the log after each, instead of expecting
  // a single entry after both.
  mixed_dtor_reset();
  int catcher_neg = thumb_catcher(-7);
  int catcher_neg_dtor_ok = strcmp(mixed_dtor_log, "a") == 0;
  mixed_dtor_reset();
  int catcher_pos = thumb_catcher(3);
  int catcher_pos_dtor_ok = strcmp(mixed_dtor_log, "a") == 0;
  if (catcher_neg != -7 || catcher_pos != 3 || !catcher_neg_dtor_ok ||
      !catcher_pos_dtor_ok)
    fail_mask |= CHK_EXC_ARM_TO_THUMB;
  fprintf(f, "step exc arm->thumb catcher_neg=%d catcher_pos=%d "
             "dtor_neg_ok=%d dtor_pos_ok=%d dtor=%s fail=0x%x\n",
          catcher_neg, catcher_pos, catcher_neg_dtor_ok,
          catcher_pos_dtor_ok, mixed_dtor_log, fail_mask);
  fflush(f);

  mixed_dtor_reset();
  int internal_neg = thumb_internal_catch(-9);
  int internal_neg_dtor_ok = strcmp(mixed_dtor_log, "i") == 0;
  mixed_dtor_reset();
  int internal_pos = thumb_internal_catch(4);
  int internal_pos_dtor_ok = strcmp(mixed_dtor_log, "i") == 0;
  if (internal_neg != -9 || internal_pos != 4 || !internal_neg_dtor_ok ||
      !internal_pos_dtor_ok)
    fail_mask |= CHK_EXC_THUMB_INTERNAL;
  fprintf(f, "step exc thumb-internal internal_neg=%d internal_pos=%d "
             "dtor_neg_ok=%d dtor_pos_ok=%d dtor=%s fail=0x%x\n",
          internal_neg, internal_pos, internal_neg_dtor_ok,
          internal_pos_dtor_ok, mixed_dtor_log, fail_mask);
  fflush(f);
  fprintf(f, "step exc done fail=0x%x\n", fail_mask);
  fflush(f);

  // --- Thumb global constructor + local static ---------------------
  if (thumb_global_ran != 42)
    fail_mask |= CHK_GLOBAL_CTOR;
  if (thumb_local_static() != 8 || thumb_local_static() != 9)
    fail_mask |= CHK_GLOBAL_CTOR;

  // --- coredll from Thumb ------------------------------------------
  if (thumb_coredll_check() != 1)
    fail_mask |= CHK_COREDLL_THUMB;

  fprintf(f, "step last done fail=0x%x\n", fail_mask);
  fflush(f);
  int write_ok = 1;
  write_ok &= fprintf(f, "fail_mask=0x%x\n", fail_mask) > 0;
  write_ok &= fprintf(f, "MIXED DONE pass=%d fail_mask=0x%x\n",
                      fail_mask == 0 ? 1 : 0, fail_mask) > 0;
  if (fflush(f) != 0)
    write_ok = 0;
  if (fclose(f) != 0)
    write_ok = 0;
  if (!write_ok)
    return 3;
  return fail_mask == 0 ? 0 : 1;
}

#else
#error "compile mixed_run.cpp with -DMIXED_ARM_TU or -DMIXED_THUMB_TU"
#endif
