//===-- crt0.c - Common WinCE process startup ---------------------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Common startup behind mainCRTStartup (crt0_main.c) and
// WinMainCRTStartup (crt0_winmain.c). The two entry points live in
// separate objects and main/WinMain are weak references below, so
// linking one entry does not require the user's program to define
// both main and WinMain; the driver picks the entry symbol
// (next-stage.md 2). (Separate entry objects alone were not enough:
// this common object referenced both symbols strongly, so a
// main-only program failed to link with an undefined WinMain.)
//
// Sequence: libc init -> .CRT$XI* / .CRT$XC* initialisers -> user entry
// -> .CRT$XP* / .CRT$XT* terminators + atexit chain -> return exit code
// to the loader. Returning from the entry point is the primary process
// termination path because this device has no ExitProcess export
// (verified against the generated coredll.def); exit() called from
// inside the program uses __wince_exit_process instead.
//
// Static initialisers: the backend places Itanium-ABI constructors
// for COFF targets in .CRT$XCU (TargetLoweringObjectFileCOFF; WinCE
// is included explicitly there -- it is not isOSWindows(), and
// without that it fell back to a MinGW-style .ctors list that
// nothing walked, so global constructors silently never ran:
// artifact9 cxx-run static FAIL with an empty .CRT$XC range).
// LLD COFF orders .CRT$X?? chunks lexicographically by the suffix
// after '$'. The sentinels below bracket each range.
//
//===----------------------------------------------------------------------===//

#include "crt_internal.h"
#include "wince_api.h"

#include <stddef.h>
#include <stdint.h>

typedef void (*void_fn)(void);
typedef int (*int_fn)(void);

/* Sentinels. `used` keeps them from being discarded; the contents are
 * never called (NULL entries are skipped by the walk). */
#define CRT_SENTINEL(name, section_name, type)                                 \
  __attribute__((section(section_name), used)) static type name = NULL

CRT_SENTINEL(__xi_a, ".CRT$XIA", int_fn);
CRT_SENTINEL(__xi_z, ".CRT$XIZ", int_fn);
CRT_SENTINEL(__xc_a, ".CRT$XCA", void_fn);
CRT_SENTINEL(__xc_z, ".CRT$XCZ", void_fn);
CRT_SENTINEL(__xp_a, ".CRT$XPA", void_fn);
CRT_SENTINEL(__xp_z, ".CRT$XPZ", void_fn);
CRT_SENTINEL(__xt_a, ".CRT$XTA", void_fn);
CRT_SENTINEL(__xt_z, ".CRT$XTZ", void_fn);

/* Run int-returning initialisers; first non-zero result aborts startup
 * with that value (the _initterm_e contract). */
static int run_int_inits(int_fn *begin, int_fn *end) {
  for (int_fn *p = begin; p < end; ++p) {
    if (*p != NULL) {
      int rc = (*p)();
      if (rc != 0)
        return rc;
    }
  }
  return 0;
}

static void run_void_fns(void_fn *begin, void_fn *end) {
  for (void_fn *p = begin; p < end; ++p)
    if (*p != NULL)
      (*p)();
}

/* --- EHABI exidx presence/order check (Phase 1d groundwork) ---
 * libunwind's baremetal EHABI path expects __exidx_start/__exidx_end
 * and a table sorted by function address for binary search. LLD COFF
 * does not sort .ARM.exidx yet, so crt0 verifies order at startup and
 * records the result; Phase 1d adds the sorted-copy fallback (with
 * prel31 recomputation) if this ever reports unsorted. The symbols are
 * weak so C-only programs without exidx link unchanged. */
extern const uint32_t __exidx_start[] __attribute__((weak));
extern const uint32_t __exidx_end[] __attribute__((weak));

/* -1 = no table, 0 = present but unsorted, 1 = present and sorted. */
int __wince_exidx_state = -1;

static int32_t prel31_decode(const uint32_t *word) {
  int32_t v = (int32_t)(*word << 1) >> 1; /* sign-extend 31 bits */
  return v + (int32_t)(uintptr_t)word;
}

static void check_exidx(void) {
  if (__exidx_start == NULL || __exidx_end <= __exidx_start) {
    __wince_exidx_state = -1;
    return;
  }
  __wince_exidx_state = 1;
  int32_t prev = prel31_decode(&__exidx_start[0]);
  for (const uint32_t *p = __exidx_start + 2; p < __exidx_end; p += 2) {
    int32_t cur = prel31_decode(&p[0]);
    if (cur < prev) {
      __wince_exidx_state = 0;
      return;
    }
    prev = cur;
  }
}

/* User entry points. Both are weak: a program defines exactly one
 * of them, and the other must resolve to NULL instead of failing
 * the link. Verified with host clang/lld on COFF-ARM: an undefined
 * weak function reference links and its .refptr slot is zero. */
extern int main(int argc, char **argv, char **envp)
    __attribute__((weak));
extern int WinMain(HINSTANCE instance, HINSTANCE prev_instance,
                   uint16_t *cmd_line, int cmd_show)
    __attribute__((weak));

/* SW_SHOWDEFAULT value from the Win32 contract. */
#define WINCE_SW_SHOWDEFAULT 10

int __wince_crt_startup(int winmain_mode) {
  /* Temporary startup markers (see crt_internal.h): the last line
   * in RESULT-STARTUP.TXT after a wedged run names the stage that
   * did not return. */
  __wince_startup_marker("S0 crt entry");
  check_exidx();

  /* argv first: __wince_build_argv needs malloc (which needs no libc
   * init beyond its own lazy arena), and libc init wants the module
   * path for the initial emulated cwd. */
  char module_path[1024];
  int argc = 0;
  char **argv = NULL;
  module_path[0] = '\0';
  int argv_rc = __wince_build_argv(&argc, &argv, module_path,
                                   sizeof(module_path));
  __wince_startup_marker("S1 argv done");

  __wince_startup_marker("S2 libc-init begin");
  __wince_libc_init(module_path);
  __wince_startup_marker("S8 libc-init done");

  int rc = run_int_inits(&__xi_a + 1, &__xi_z);
  if (rc != 0) {
    __wince_libc_fini();
    return rc;
  }
  run_void_fns(&__xc_a + 1, &__xc_z);
  __wince_startup_marker("S9 static-inits done, main begin");

  if (winmain_mode ? WinMain == NULL : main == NULL) {
    /* Entry symbol and user program disagree (e.g. mainCRTStartup
     * linked against a WinMain-only program). There is no console
     * to report to; a distinctive exit code is the diagnostic. */
    __wince_libc_fini();
    return 127;
  }

  if (winmain_mode) {
    uint16_t *cmd = GetCommandLineW();
    static uint16_t empty_cmd[] = {0};
    rc = WinMain((HINSTANCE)GetModuleHandleW(NULL), NULL,
                 cmd != NULL ? cmd : empty_cmd, WINCE_SW_SHOWDEFAULT);
  } else {
    if (argv_rc != 0) {
      /* Out of memory before main: still call main with a minimal
       * argv so the program can report the failure itself. */
      static char empty_arg[] = "";
      static char *fallback_argv[] = {empty_arg, NULL};
      argc = 1;
      argv = fallback_argv;
    }
    rc = main(argc, argv, environ);
  }
  __wince_startup_marker("S10 main done");

  /* Termination: pre-terminators, atexit chain + stdio flush (inside
   * __wince_libc_fini), then terminators. exit() from user code runs
   * the same fini path via libc-min/src/exit.c but cannot run the
   * .CRT$XP/XT ranges; static destructors registered through
   * __cxa_atexit are covered either way, which is the Itanium-ABI
   * norm. The XP/XT ranges exist for MSVC-style registrants. */
  run_void_fns(&__xp_a + 1, &__xp_z);
  __wince_libc_fini();
  run_void_fns(&__xt_a + 1, &__xt_z);

  return rc;
}
