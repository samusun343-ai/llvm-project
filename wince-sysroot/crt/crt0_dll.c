//===-- crt0_dll.c - DllMainCRTStartup for WinCE DLLs -------------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// DLL startup (design/compiler-gaps.md chapter 4, stage D1;
// design/dll.md).  The driver names DllMainCRTStartup as the entry
// point for `clang -shared --target=armv5te-unknown-wince`
// (CrossWindows.cpp, no leading underscore on ARM WinCE), and this
// object -- a libwince-crt.a member, pulled in only when that entry
// symbol is demanded -- is the implementation.  Executables never
// reference it, so exe links are unchanged.
//
// Sequence, mirroring crt0.c for executables:
//   DLL_PROCESS_ATTACH: .exidx order check -> libc init (this
//     image's own libc copy, cwd seeded from this DLL's directory)
//     -> .CRT$XIA..XIZ / .CRT$XCA..XCZ initialisers (C++ global
//     constructors register their destructors through this image's
//     __cxa_atexit registry) -> user DllMain (weak; absent means
//     TRUE).  Any failure unwinds what already ran and returns
//     FALSE, which tells the loader to fail the load; the loader
//     will not then call DLL_PROCESS_DETACH.
//   DLL_PROCESS_DETACH: user DllMain first (while the runtime is
//     still up, the mirror of attach), then .CRT$XPA..XPZ,
//     __wince_libc_fini (atexit/__cxa_atexit chain in reverse
//     registration order, stdio flush, fd table close), then
//     .CRT$XTA..XTZ.
//   DLL_THREAD_ATTACH / DLL_THREAD_DETACH: forwarded to the user
//     DllMain only.  There is no per-thread runtime registration in
//     D1: emutls thread contexts are registered by the pthread
//     layer's CreateThread trampoline for threads this image
//     creates, and foreign threads (created by the exe or coredll)
//     calling into this DLL share emutls' default context, exactly
//     as they do when calling into the exe.  Registering foreign
//     threads here would need a per-thread handle store, and this
//     device has no TlsAlloc to build one on (wince_api.h).
//
// Runtime duplication contract (the D1 boundary): the exe and each
// DLL statically link their own libc/libc++abi/libunwind copies.
// State is therefore per-image -- malloc arena, fd table, errno
// (emutls), atexit registry, __cxa_eh_globals, stdio.  What is
// supported in D1 is everything that stays inside one image:
// exceptions thrown and caught inside the DLL (its own .exidx is
// synthesised/sorted by LLD under the windowsce subsystem gate,
// which does not distinguish exe from DLL -- Driver.cpp/Writer.cpp),
// malloc/free pairs inside the DLL, global constructors/destructors,
// atexit.
//
// Stage D2 (unwind_hub.h, design/dll.md) bridges exceptions across
// images through the exe hub: at PROCESS_ATTACH, before libc init
// and initialisers, this crt looks up __wince_unwind_hub_v1 in the
// exe module and registers this image's .text/.exidx ranges, so
// every image's unwinder can find every registered image's table
// (exe throw -> DLL catch, DLL throw -> exe catch, DLL -> DLL).
// When the exe links libc++abi, __cxa_eh_globals and exception
// allocation/free also delegate to the exe, making caught/
// propagating stacks, rethrow and uncaught_exceptions() coherent
// and exception-object frees same-arena.  Catch matching relies on
// name-based COFF RTTI comparison, not typeinfo pointer identity.
// With no hub (foreign exe, -nostartfiles exe) the D1 contract
// applies unchanged: exported functions must catch everything and
// return error codes, the same contract as the coredll callback
// boundary.  Still NOT shared in D2 (D3, undecided): general
// malloc/free, FILE*/fd/errno/emutls state, atexit registries,
// terminate/unexpected handlers, typeinfo/vtable identity.
//
// Loader-context constraints, same status as delay-load's
// (design/delayload.md): initialisers and DllMain run in loader
// context.  Whether CE serialises that the way desktop Windows
// does is unmeasured.  Do not LoadLibrary, create threads and wait
// on them, or call delay-loaded functions from initialisers or
// DllMain; do not depend on the exe's runtime being initialised
// (a statically imported DLL attaches before the exe's crt0 runs).
//
// Unload/reload: after DETACH the state machine returns to
// uninitialised and the libc init/fini latches are cleared
// (__wince_libc_reset_after_fini), so a FreeLibrary followed by a
// fresh LoadLibrary re-runs initialisers whether or not the loader
// re-mapped a pristine image.  What cannot be rewound: heap arenas
// (malloc blocks outstanding at detach leak; the arena list itself
// stays valid if .data persisted, and is rebuilt if it did not),
// emutls slots, and any OS handles user code leaked.  Detach also
// assumes no thread is still executing inside this DLL; the loader
// cannot know, and neither can we.
//
//===----------------------------------------------------------------------===//

#include "crt_internal.h"
#include "unwind_hub.h"
#include "utfconv.h"
#include "wince_api.h"
#include "unwind_pe.h"

#include <stddef.h>
#include <stdint.h>

typedef void (*void_fn)(void);
typedef int (*int_fn)(void);

/* Sentinels bracketing the initialiser/terminator ranges, same
 * scheme as crt0.c.  They are static, so if a link ever pulls both
 * crt0.o and crt0_dll.o into one image the ranges simply contain
 * two NULL sentinels each and both walks skip them. */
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

/* EHABI exidx presence/order check, same as crt0.c.  The result
 * symbol is a weak definition here and in crt0.c so the two objects
 * can coexist in one image without a duplicate-symbol error; in
 * the normal case exactly one of them is linked. */
extern const uint32_t __exidx_start[] __attribute__((weak));
extern const uint32_t __exidx_end[] __attribute__((weak));

/* -1 = no table, 0 = present but unsorted, 1 = present and sorted. */
__attribute__((weak)) int __wince_exidx_state = -1;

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

/* --- Cross-image unwind hub client (stage D2, unwind_hub.h) ---
 * Discovery runs at PROCESS_ATTACH before libc init: it needs only
 * coredll module APIs, and registration must precede initialisers
 * so a throw from an initialiser can already unwind through exe
 * and sibling-DLL frames.  The hub pointer and entry are kept for
 * detach-time unregistration and for the libunwind/libc++abi weak
 * bridges below.  All of this is plain .data in this image; the
 * registry itself lives in the exe. */

extern const char __wince_text_start[] __attribute__((weak));
extern const char __wince_text_end[] __attribute__((weak));

/* 0 = no hub, 1 = registered, 2 = registered + libc++abi
 * delegation active.  Read by tests/diagnostics; written only by
 * the attach/detach path in this file. */
volatile int __wince_unwind_hub_state;

/* Discovery diagnostics (read by the dll sample): hub_state stayed 0
 * on device (artifact29/37) even with the stack scan, and which
 * stage fails -- no foreign return address on the stack, allocation
 * base not a readable PE header, export not found, hub rejected --
 * was never measured.  [0]=discover calls that scanned,
 * [1]=distinct foreign allocation bases seen, [2]=of those, bases
 * validated as PE images, [3]=export lookups that found the hub,
 * [4]=own image base, [5]=first foreign allocation base,
 * [6]=stack words scanned, [7]=VirtualQuery failures on candidates. */
volatile unsigned __wince_unwind_hub_debug[24];

static const __wince_unwind_hub *unwind_hub;
static __wince_unwind_entry unwind_self_entry;
static int unwind_registered;

typedef const __wince_unwind_hub *(*hub_fn)(void);

/* Hub discovery.  The desktop route -- GetModuleHandleW(NULL) +
 * GetProcAddressA -- does not work on CE (measured, unwind_pe.h):
 * the NULL handle is 0x42 and GetProcAddress rejects it, the exe
 * file name does not resolve, and LoadLibraryW on the exe fails.
 * What works is finding a return address that points into the exe
 * (the LoadLibraryW caller at PROCESS_ATTACH, or the exported
 * function's caller on the first cross-image throw) and parsing
 * that image's export directory for __wince_unwind_hub_v1.  The
 * stack scan is bounded by the stack region VirtualQuery reports,
 * candidate images are validated as PE and deduplicated by
 * allocation base, and the export name must match exactly, so
 * coredll/loader frames and stray stack words are skipped safely.
 * Discovery is attempted at attach and retried lazily from the
 * delegation/lookup bridges (a statically imported DLL attaches
 * with only loader frames on the stack); it stops at detach. */
static int hub_discovery_enabled;
static int hub_discovering;

static int try_hub(hub_fn get_hub) {
  if (get_hub == NULL)
    return 0;
  const __wince_unwind_hub *hub = get_hub();
  if (hub == NULL || hub->version < 1 ||
      hub->size < sizeof(__wince_unwind_hub) || hub->register_image == NULL ||
      hub->unregister_image == NULL || hub->lookup == NULL)
    return 0;
  unwind_self_entry.text_start = (uintptr_t)__wince_text_start;
  unwind_self_entry.text_end = (uintptr_t)__wince_text_end;
  unwind_self_entry.exidx_start = (uintptr_t)__exidx_start;
  unwind_self_entry.exidx_end = (uintptr_t)__exidx_end;
  if (!hub->register_image(&unwind_self_entry))
    return 0; /* registry full: D1 contract, load still succeeds */
  unwind_hub = hub;
  unwind_registered = 1;
  __wince_unwind_hub_state = (hub->flags & WINCE_UNWIND_HUB_HAS_CXXABI) ? 2 : 1;
  return 1;
}

static void discover_hub(void) {
  if (unwind_hub != NULL || !hub_discovery_enabled || hub_discovering)
    return;
  if (__wince_text_start == NULL || __exidx_start == NULL ||
      __exidx_end <= __exidx_start)
    return; /* no unwind table to register */
  hub_discovering = 1;
  /* Desktop route first: harmless where it works. */
  HMODULE exe = GetModuleHandleW(NULL);
  if (exe != NULL &&
      try_hub((hub_fn)GetProcAddressA(exe, "__wince_unwind_hub_v1"))) {
    hub_discovering = 0;
    return;
  }
  uintptr_t own_base = wince_pe_image_base(__wince_text_start);
  if (__wince_unwind_hub_debug[0] == 0) {
    /* Raw VirtualQuery dump for a known own-image address and the
     * stack: artifact38 showed own_base=0 and zero validated bases,
     * so either the struct layout or the header-mapping assumption
     * is wrong; these fields distinguish them. */
    WINCE_MEMORY_BASIC_INFORMATION info;
    size_t rc = VirtualQuery(__wince_text_start, &info, sizeof(info));
    __wince_unwind_hub_debug[8] = (unsigned)rc;
    __wince_unwind_hub_debug[9] = (unsigned)(uintptr_t)info.base_address;
    __wince_unwind_hub_debug[10] = (unsigned)(uintptr_t)info.allocation_base;
    __wince_unwind_hub_debug[11] = (unsigned)info.allocation_protect;
    __wince_unwind_hub_debug[12] = (unsigned)info.region_size;
    __wince_unwind_hub_debug[13] = (unsigned)info.state;
    __wince_unwind_hub_debug[14] = (unsigned)info.protect;
    __wince_unwind_hub_debug[15] = (unsigned)info.type;
    if (info.allocation_base != NULL && info.state == 0x1000)
      __wince_unwind_hub_debug[16] =
          *(const volatile unsigned *)info.allocation_base;
    volatile uintptr_t stack_marker = 0;
    rc = VirtualQuery((const void *)&stack_marker, &info, sizeof(info));
    __wince_unwind_hub_debug[17] = (unsigned)rc;
    __wince_unwind_hub_debug[18] = (unsigned)(uintptr_t)info.base_address;
    __wince_unwind_hub_debug[19] = (unsigned)(uintptr_t)info.allocation_base;
    __wince_unwind_hub_debug[20] = (unsigned)info.region_size;
    __wince_unwind_hub_debug[21] = (unsigned)info.state;
    __wince_unwind_hub_debug[22] = (unsigned)(uintptr_t)__wince_text_start;
    __wince_unwind_hub_debug[23] = (unsigned)(uintptr_t)&stack_marker;
  }
  __wince_unwind_hub_debug[0]++;
  __wince_unwind_hub_debug[4] = (unsigned)own_base;
  volatile uintptr_t marker = 0;
  WINCE_MEMORY_BASIC_INFORMATION stack_info;
  if (VirtualQuery((const void *)&marker, &stack_info,
                   sizeof(stack_info)) != 0) {
    uintptr_t scan = (uintptr_t)&marker;
    uintptr_t scan_end =
        (uintptr_t)stack_info.base_address + stack_info.region_size;
    /* The return address we need is within a few frames; cap the
     * scan so a huge committed stack region cannot turn discovery
     * into a long VirtualQuery walk in loader context. */
    if (scan_end > scan + 16384)
      scan_end = scan + 16384;
    uintptr_t seen[16];
    unsigned seen_count = 0;
    for (; scan + sizeof(uintptr_t) <= scan_end && unwind_hub == NULL;
         scan += sizeof(uintptr_t)) {
      __wince_unwind_hub_debug[6]++;
      uintptr_t candidate = *(const uintptr_t *)scan & ~(uintptr_t)1;
      if (candidate < 0x10000 || (candidate & 1) != 0)
        continue;
      /* Raw allocation base first, for diagnostics: wince_pe_image_base
       * also requires a readable PE header at the base, which is the
       * unmeasured assumption this distinguishes. */
      WINCE_MEMORY_BASIC_INFORMATION cand_info;
      if (VirtualQuery((const void *)candidate, &cand_info,
                       sizeof(cand_info)) == 0) {
        __wince_unwind_hub_debug[7]++;
        continue;
      }
      uintptr_t alloc_base = (uintptr_t)cand_info.allocation_base;
      if (alloc_base == 0 || alloc_base == own_base)
        continue;
      unsigned i;
      for (i = 0; i < seen_count; ++i)
        if (seen[i] == alloc_base)
          break;
      if (i < seen_count)
        continue;
      if (seen_count < sizeof(seen) / sizeof(seen[0]))
        seen[seen_count++] = alloc_base;
      __wince_unwind_hub_debug[1]++;
      if (__wince_unwind_hub_debug[5] == 0)
        __wince_unwind_hub_debug[5] = (unsigned)alloc_base;
      uintptr_t base = wince_pe_image_base((const void *)candidate);
      if (base == 0)
        continue;
      __wince_unwind_hub_debug[2]++;
      void *export_fn = wince_pe_find_export(base, "__wince_unwind_hub_v1");
      if (export_fn != NULL)
        __wince_unwind_hub_debug[3]++;
      try_hub((hub_fn)export_fn);
    }
  }
  hub_discovering = 0;
}

static void unwind_hub_attach(void) {
  unwind_hub = NULL;
  unwind_registered = 0;
  __wince_unwind_hub_state = 0;
  hub_discovery_enabled = 1;
  discover_hub();
}

static void unwind_hub_detach(void) {
  hub_discovery_enabled = 0;
  if (unwind_registered && unwind_hub != NULL)
    unwind_hub->unregister_image(&unwind_self_entry);
  unwind_hub = NULL;
  unwind_registered = 0;
  __wince_unwind_hub_state = 0;
}

/* libunwind bridge: foreign-PC .exidx discovery for this image's
 * unwinder.  Also covers sibling DLLs, because the hub registry
 * holds every registered image, not just the exe.  Weak: a DLL
 * link also pulls crt0.o out of libwince-crt.a (libunwind's
 * reference to this symbol is satisfied by the first archive
 * member defining it), and crt0.c's strong definition -- the hub
 * registry itself -- must win without a duplicate-symbol warning.
 * In a DLL-only link this weak definition is the one used. */
__attribute__((weak)) int
__wince_unwind_lookup(uintptr_t pc, uintptr_t *exidx_start,
                      uintptr_t *exidx_end) {
  discover_hub();
  if (unwind_hub != NULL &&
      unwind_hub->lookup(pc, exidx_start, exidx_end))
    return 1;
  /* No hub (or unregistered image): derive the .exidx range from
   * the owning image's PE headers. */
  return wince_pe_exidx_for_pc(pc, exidx_start, exidx_end);
}

/* libc++abi bridges.  Delegation is active only when the exe
 * links libc++abi (hub flag); otherwise these return 0 and this
 * image's libc++abi uses its own eh_globals/allocator, exactly as
 * in D1.  Note the exe's __cxa_eh_globals is thread_local in the
 * exe image (emutls): a thread registered with the exe's emutls
 * (created through the exe's pthread layer, or the main thread)
 * gets its own globals; a thread created by this DLL's pthread
 * layer is unknown to the exe's emutls and shares its default
 * context, the same pre-existing limitation as foreign threads
 * calling into the exe (see the header comment). */
static int eh_delegation_active(void) {
  discover_hub();
  return unwind_hub != NULL &&
         (unwind_hub->flags & WINCE_UNWIND_HUB_HAS_CXXABI) != 0;
}

int __wince_eh_globals_delegate(void **out) {
  if (!eh_delegation_active() || unwind_hub->get_eh_globals == NULL)
    return 0;
  *out = unwind_hub->get_eh_globals();
  return *out != NULL;
}

int __wince_eh_allocate_delegate(int kind, size_t thrown_size, void **out) {
  if (!eh_delegation_active())
    return 0;
  if (kind == 0 && unwind_hub->allocate_exception != NULL) {
    *out = unwind_hub->allocate_exception(thrown_size);
    return 1; /* NULL out = allocation failure; caller terminates */
  }
  if (kind == 1 && unwind_hub->allocate_dependent_exception != NULL) {
    *out = unwind_hub->allocate_dependent_exception();
    return 1;
  }
  return 0;
}

int __wince_eh_free_delegate(int kind, void *object) {
  if (!eh_delegation_active())
    return 0;
  if (kind == 0 && unwind_hub->free_exception != NULL) {
    unwind_hub->free_exception(object);
    return 1;
  }
  if (kind == 1 && unwind_hub->free_dependent_exception != NULL) {
    unwind_hub->free_dependent_exception(object);
    return 1;
  }
  return 0;
}

/* User DllMain, weak: a DLL that does not define one gets TRUE for
 * every reason.  Signature follows the Win32 contract with plain C
 * types (no windows.h in this sysroot). */
extern BOOL DllMain(HINSTANCE instance, DWORD reason, void *reserved)
    __attribute__((weak));

/* Reason codes (Win32 contract values). */
#define WINCE_DLL_PROCESS_DETACH 0u
#define WINCE_DLL_PROCESS_ATTACH 1u
#define WINCE_DLL_THREAD_ATTACH 2u
#define WINCE_DLL_THREAD_DETACH 3u

/* State machine.  The loader is expected to serialise PROCESS
 * attach/detach for a given image; the intermediate states exist so
 * a recursive entry (an initialiser that somehow re-enters this
 * DLL's entry point) fails cleanly instead of re-running the
 * initialiser walk. */
enum dll_state {
  DLL_UNINITIALISED = 0,
  DLL_INITIALISING,
  DLL_INITIALISED,
  DLL_TERMINATING
};
static volatile int dll_state;

/* Full path of this DLL in UTF-8, for libc init's cwd seeding.
 * GetModuleFileNameW with the instance handle the loader passed;
 * if that yields nothing (handle semantics on CE are unmeasured),
 * libc init falls back to cwd "/".  Fixed buffers: malloc is not
 * up yet, and must not be needed to bring it up. */
static void module_path_utf8(HINSTANCE instance, char *dst, size_t cap) {
  static uint16_t units[512];
  dst[0] = '\0';
  DWORD got = GetModuleFileNameW((HMODULE)instance, units,
                                 (DWORD)(sizeof(units) / sizeof(units[0])));
  if (got == 0 || got >= sizeof(units) / sizeof(units[0]))
    return;
  __wince_utf16_to_utf8(dst, cap, units);
}

/* Run terminators + libc fini in exe-crt0 order.  Used by both
 * PROCESS_DETACH and the attach-failure unwind. */
static void run_terminators(void) {
  run_void_fns(&__xp_a + 1, &__xp_z);
  __wince_libc_fini();
  run_void_fns(&__xt_a + 1, &__xt_z);
  __wince_libc_reset_after_fini();
}

BOOL DllMainCRTStartup(HINSTANCE instance, DWORD reason, void *reserved) {
  switch (reason) {
  case WINCE_DLL_PROCESS_ATTACH: {
    if (dll_state == DLL_INITIALISED)
      return 1; /* already up; loader refcounting is its business */
    if (dll_state != DLL_UNINITIALISED)
      return 0; /* recursive entry during init/fini */
    dll_state = DLL_INITIALISING;

    check_exidx();
    /* D2: register with the exe unwind hub before libc init and
     * initialisers, so throws from initialisers can already cross
     * image boundaries.  No hub is not a load failure (D1). */
    unwind_hub_attach();

    char module_path[1024];
    module_path_utf8(instance, module_path, sizeof(module_path));
    __wince_libc_init(module_path);

    int rc = run_int_inits(&__xi_a + 1, &__xi_z);
    if (rc != 0) {
      /* Initialiser failure: unwind and fail the load.  The XC
       * range has not run, so only libc fini (which also drains
       * any atexit registrations the XI range made). */
      __wince_libc_fini();
      __wince_libc_reset_after_fini();
      unwind_hub_detach();
      dll_state = DLL_UNINITIALISED;
      return 0;
    }
    run_void_fns(&__xc_a + 1, &__xc_z);

    if (DllMain != NULL && !DllMain(instance, reason, reserved)) {
      /* User DllMain vetoed the load: full unwind, no DETACH will
       * follow. */
      run_terminators();
      unwind_hub_detach();
      dll_state = DLL_UNINITIALISED;
      return 0;
    }

    dll_state = DLL_INITIALISED;
    return 1;
  }

  case WINCE_DLL_PROCESS_DETACH: {
    if (dll_state != DLL_INITIALISED)
      return 1; /* attach never completed; nothing to unwind */
    dll_state = DLL_TERMINATING;

    /* User DllMain first, while the runtime is still up.
     * reserved != NULL means the process is terminating rather
     * than FreeLibrary; the full fini still runs (atexit handlers
     * and static destructors are exactly what process exit owes),
     * accepting that other DLLs may already be gone -- the same
     * exposure the exe crt0 fini has. */
    if (DllMain != NULL)
      (void)DllMain(instance, reason, reserved);
    run_terminators();
    /* Unregister last: terminators/atexit handlers may still throw
     * and catch across images while they run.  After this returns
     * the image may be unmapped, so the registry must not keep
     * pointing at its .exidx. */
    unwind_hub_detach();

    dll_state = DLL_UNINITIALISED;
    return 1;
  }

  case WINCE_DLL_THREAD_ATTACH:
  case WINCE_DLL_THREAD_DETACH:
    /* No per-thread runtime work in D1 (see header).  Forward to
     * the user DllMain only once the DLL is fully up: a thread
     * attach racing process attach would otherwise observe a
     * half-initialised runtime. */
    if (dll_state == DLL_INITIALISED && DllMain != NULL)
      return DllMain(instance, reason, reserved);
    return 1;

  default:
    return 1;
  }
}
