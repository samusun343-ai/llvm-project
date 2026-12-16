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
/* [96..335]: address-space walk allocation records, 5 words each
 * (base, first region_size, type, state | protect<<20, first word
 * at base+fn_rva or 0 when not safely readable), up to 48. */
volatile unsigned __wince_unwind_hub_debug[384];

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

/* Exe-file hub lookup.  Measured on device (artifact39): VirtualQuery
 * on an image address returns the correct allocation base, but image
 * regions report state=MEM_RESERVE / protect=PAGE_NOACCESS /
 * type=MEM_IMAGE, and the header page is not readable through the
 * allocation base -- wince_pe_image_base therefore never validated
 * any image (own_base=0, zero validated bases) and hub_state stayed
 * 0.  The exe file itself is readable, though: GetModuleFileNameW
 * (NULL) returns its path (probe30, dll sample exe_path_units), so
 * parse the hub export RVA out of the file, then verify a stack
 * candidate's allocation base really is that exe before calling
 * base+fn_rva: the candidate offset must lie in the exe's .text,
 * VirtualQuery(base+fn_rva) must report the same allocation, and
 * the first 16 bytes there must match the file bytes (relocations
 * do not touch the getter's first instructions).  Plain coredll
 * file I/O + static buffers: safe before libc init, in loader
 * context, and on the lazy retry path during unwinding. */
static int hub_exe_parsed; /* 0=untried 1=ok -1=failed */
static uint32_t hub_exe_fn_rva;
static uint32_t hub_exe_size;
static uint32_t hub_exe_text_va;
static uint32_t hub_exe_text_vsize;
static unsigned char hub_exe_fn_bytes[16];
static uint32_t hub_exe_sec_va[16];
static uint32_t hub_exe_sec_vsize[16];
static uint32_t hub_exe_sec_raw[16];
static unsigned hub_exe_sec_count;

static int hub_read_at(HANDLE file, uint32_t offset, void *buf, uint32_t len) {
  DWORD nread = 0;
  if (SetFilePointer(file, (int32_t)offset, NULL, WINCE_FILE_BEGIN) ==
      WINCE_INVALID_SET_FILE_POINTER)
    return 0;
  return ReadFile(file, buf, len, &nread, NULL) && nread == len;
}

static uint32_t hub_rva_to_off(uint32_t rva) {
  for (unsigned i = 0; i < hub_exe_sec_count; ++i) {
    if (rva >= hub_exe_sec_va[i] &&
        rva - hub_exe_sec_va[i] < hub_exe_sec_vsize[i])
      return hub_exe_sec_raw[i] + (rva - hub_exe_sec_va[i]);
  }
  return 0xFFFFFFFFu;
}

static int hub_parse_exe_file(void) {
  if (hub_exe_parsed != 0)
    return hub_exe_parsed > 0;
  hub_exe_parsed = -1;
  static WCHAR path[512];
  DWORD path_len = GetModuleFileNameW(NULL, path, 512);
  __wince_unwind_hub_debug[31] = (unsigned)path_len;
  if (path_len == 0 || path_len >= 512)
    return 0;
  __wince_unwind_hub_debug[24] = 1;
  HANDLE file = CreateFileW(path, WINCE_GENERIC_READ, WINCE_FILE_SHARE_RW,
                            NULL, WINCE_OPEN_EXISTING,
                            WINCE_FILE_ATTRIBUTE_NORMAL, NULL);
  if (file == WINCE_INVALID_HANDLE_VALUE)
    return 0;
  __wince_unwind_hub_debug[24] = 2;
  static unsigned char hdr[0x1000];
  int ok = 0;
  if (hub_read_at(file, 0, hdr, sizeof(hdr)) && hdr[0] == 'M' &&
      hdr[1] == 'Z') {
    uint32_t lfanew = wince_pe_rd32(hdr + 0x3C);
    if (lfanew >= 0x40 && lfanew + 24 + 96 + 8 <= sizeof(hdr)) {
      const unsigned char *nt = hdr + lfanew;
      const unsigned char *opt = nt + 24;
      unsigned sections = wince_pe_rd16(nt + 6);
      unsigned opt_size = wince_pe_rd16(nt + 20);
      if (nt[0] == 'P' && nt[1] == 'E' && nt[2] == 0 && nt[3] == 0 &&
          wince_pe_rd16(opt) == 0x10B && sections > 0 && sections <= 16 &&
          lfanew + 24 + opt_size + sections * 40 <= sizeof(hdr)) {
        __wince_unwind_hub_debug[24] = 3;
        hub_exe_size = wince_pe_rd32(opt + 56);
        hub_exe_sec_count = sections;
        const unsigned char *sec = nt + 24 + opt_size;
        for (unsigned i = 0; i < sections; ++i, sec += 40) {
          hub_exe_sec_vsize[i] = wince_pe_rd32(sec + 8);
          hub_exe_sec_va[i] = wince_pe_rd32(sec + 12);
          hub_exe_sec_raw[i] = wince_pe_rd32(sec + 20);
          if (sec[0] == '.' && sec[1] == 't' && sec[2] == 'e' &&
              sec[3] == 'x' && sec[4] == 't' && sec[5] == 0) {
            hub_exe_text_va = hub_exe_sec_va[i];
            hub_exe_text_vsize = hub_exe_sec_vsize[i];
          }
        }
        uint32_t dir_rva = wince_pe_rd32(opt + 96);
        uint32_t dir_size = wince_pe_rd32(opt + 100);
        uint32_t dir_off = hub_rva_to_off(dir_rva);
        unsigned char dir[40];
        if (dir_rva != 0 && dir_size >= 40 && dir_off != 0xFFFFFFFFu &&
            hub_read_at(file, dir_off, dir, sizeof(dir))) {
          __wince_unwind_hub_debug[24] = 4;
          uint32_t num_funcs = wince_pe_rd32(dir + 20);
          uint32_t num_names = wince_pe_rd32(dir + 24);
          uint32_t addr_funcs = wince_pe_rd32(dir + 28);
          uint32_t addr_names = wince_pe_rd32(dir + 32);
          uint32_t addr_ordinals = wince_pe_rd32(dir + 36);
          static const char want[] = "__wince_unwind_hub_v1";
          if (num_names <= 8192) {
            for (uint32_t i = 0; i < num_names && !ok; ++i) {
              unsigned char word[4];
              uint32_t name_off = hub_rva_to_off(addr_names + i * 4);
              if (name_off == 0xFFFFFFFFu ||
                  !hub_read_at(file, name_off, word, 4))
                break;
              uint32_t name_rva = wince_pe_rd32(word);
              uint32_t str_off = hub_rva_to_off(name_rva);
              if (str_off == 0xFFFFFFFFu)
                continue;
              char name[32];
              if (!hub_read_at(file, str_off, name, sizeof(name)))
                continue;
              unsigned j = 0;
              while (want[j] != 0 && name[j] == want[j])
                ++j;
              if (want[j] != 0 || name[j] != 0)
                continue;
              __wince_unwind_hub_debug[24] = 5;
              uint32_t ord_off = hub_rva_to_off(addr_ordinals + i * 2);
              unsigned char ord_word[2];
              if (ord_off == 0xFFFFFFFFu ||
                  !hub_read_at(file, ord_off, ord_word, 2))
                break;
              uint32_t ordinal = wince_pe_rd16(ord_word);
              if (ordinal >= num_funcs)
                break;
              uint32_t fn_off = hub_rva_to_off(addr_funcs + ordinal * 4);
              if (fn_off == 0xFFFFFFFFu ||
                  !hub_read_at(file, fn_off, word, 4))
                break;
              uint32_t fn_rva = wince_pe_rd32(word);
              if (fn_rva == 0 || fn_rva >= hub_exe_size ||
                  (fn_rva >= dir_rva && fn_rva < dir_rva + dir_size))
                break; /* absent or forwarded */
              uint32_t fn_file_off = hub_rva_to_off(fn_rva);
              if (fn_file_off == 0xFFFFFFFFu ||
                  !hub_read_at(file, fn_file_off, hub_exe_fn_bytes,
                               sizeof(hub_exe_fn_bytes)))
                break;
              hub_exe_fn_rva = fn_rva;
              __wince_unwind_hub_debug[24] = 6;
              ok = 1;
            }
          }
        }
      }
    }
  }
  CloseHandle(file);
  __wince_unwind_hub_debug[25] = hub_exe_fn_rva;
  __wince_unwind_hub_debug[26] = hub_exe_size;
  __wince_unwind_hub_debug[27] = hub_exe_text_va;
  __wince_unwind_hub_debug[28] = hub_exe_text_vsize;
  if (ok)
    hub_exe_parsed = 1;
  return ok;
}

/* First word at alloc_base+fn_rva from the last verify attempt
 * (0 when the page was not safely readable); the walk records it
 * per allocation so the exe's real placement is visible even when
 * every verify fails. */
static unsigned hub_last_fn_word;

/* Verify alloc_base is the exe image the file parse described, and
 * return the hub getter address, or NULL.  The allocation type is
 * deliberately not required to be MEM_IMAGE: artifact46 walked 30
 * MEM_IMAGE bases with zero byte matches and the exe (preferred
 * base 0x400000) never appeared, so the exe allocation may report
 * a different type and the old type check rejected it before the
 * byte compare ever ran.  The 16-byte compare is the protection;
 * the guard below only decides whether dereferencing is safe.
 * MEM_IMAGE pages measured readable even when VirtualQuery says
 * MEM_RESERVE/PAGE_NOACCESS (artifact39/46, coredll); other types
 * are read only when committed with a readable protection. */
static void *hub_verify_exe_base(uintptr_t alloc_base, uintptr_t candidate) {
  hub_last_fn_word = 0;
  if (!hub_parse_exe_file())
    return NULL;
  /* WinCE allocation_base is a 64KiB slot-chunk base, not the image
   * base (measured 2026-12-16: exe text spans slots 0x10000..
   * 0x70000, VirtualQuery(main).allocation_base=0x10000 but
   * VirtualQuery(lang_start).allocation_base=0x30000 and the hub
   * getter page reports 0x70000).  The old same-allocation check
   * therefore rejected the real exe base on every attempt
   * (debug[29]=48 tries, debug[30]=0 matches, hub_state stayed 0
   * for a Rust exe).  Scan image-base candidates down from the
   * slot base in 64KiB steps; the candidate must lie in the exe
   * .text range relative to the candidate base, and the 16-byte
   * getter compare is the protection against a wrong base. */
  uintptr_t slot = alloc_base & ~(uintptr_t)0xffff;
  for (uintptr_t base = slot; base >= 0x10000; base -= 0x10000) {
    if (candidate < base)
      break;
    uintptr_t off = candidate - base;
    if (off >= hub_exe_size)
      break;
    if (off < hub_exe_text_va ||
        off - hub_exe_text_va >= hub_exe_text_vsize)
      continue;
    __wince_unwind_hub_debug[29]++;
    uintptr_t fn_addr = base + hub_exe_fn_rva;
    WINCE_MEMORY_BASIC_INFORMATION info;
    if (VirtualQuery((const void *)fn_addr, &info, sizeof(info)) == 0)
      continue;
    if (info.type != 0x1000000u /* MEM_IMAGE */ &&
        (info.state != 0x1000u /* MEM_COMMIT */ ||
         (info.protect & 0x100u) != 0 /* PAGE_GUARD */ ||
         ((info.protect & 0xFFu) != 0x02u /* READONLY */ &&
          (info.protect & 0xFFu) != 0x04u /* READWRITE */ &&
          (info.protect & 0xFFu) != 0x08u /* WRITECOPY */ &&
          (info.protect & 0xFFu) != 0x20u /* EXECUTE_READ */ &&
          (info.protect & 0xFFu) != 0x40u /* EXECUTE_READWRITE */ &&
          (info.protect & 0xFFu) != 0x80u /* EXECUTE_WRITECOPY */))) {
      __wince_unwind_hub_debug[83]++; /* guard rejects */
      __wince_unwind_hub_debug[84] = (unsigned)info.type;
      __wince_unwind_hub_debug[85] =
          (unsigned)info.state | ((unsigned)info.protect << 20);
      continue;
    }
    const unsigned char *mem = (const unsigned char *)fn_addr;
    __wince_unwind_hub_debug[33] = (unsigned)candidate;
    for (unsigned i = 0; i < 16; i += 4)
      __wince_unwind_hub_debug[34 + i / 4] =
          (unsigned)mem[i] | ((unsigned)mem[i + 1] << 8) |
          ((unsigned)mem[i + 2] << 16) | ((unsigned)mem[i + 3] << 24);
    for (unsigned i = 0; i < 16; i += 4)
      __wince_unwind_hub_debug[38 + i / 4] =
          (unsigned)hub_exe_fn_bytes[i] |
          ((unsigned)hub_exe_fn_bytes[i + 1] << 8) |
          ((unsigned)hub_exe_fn_bytes[i + 2] << 16) |
          ((unsigned)hub_exe_fn_bytes[i + 3] << 24);
    hub_last_fn_word = __wince_unwind_hub_debug[34];
    unsigned matched = 1;
    for (unsigned i = 0; i < sizeof(hub_exe_fn_bytes); ++i)
      if (mem[i] != hub_exe_fn_bytes[i])
        matched = 0;
    if (!matched)
      continue;
    __wince_unwind_hub_debug[30]++;
    __wince_unwind_hub_debug[90] = (unsigned)base;
    return (void *)fn_addr;
  }
  return NULL;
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
  uintptr_t own_base = 0;
  {
    WINCE_MEMORY_BASIC_INFORMATION own_info;
    if (VirtualQuery(__wince_text_start, &own_info, sizeof(own_info)) != 0)
      own_base = (uintptr_t)own_info.allocation_base;
  }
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
    /* Region above the marker region at [60..63]: is the scan
     * truncated before the exe frames? */
    {
      WINCE_MEMORY_BASIC_INFORMATION next_info;
      uintptr_t region_end =
          (uintptr_t)stack_info.base_address + stack_info.region_size;
      if (VirtualQuery((const void *)region_end, &next_info,
                       sizeof(next_info)) != 0) {
        __wince_unwind_hub_debug[60] =
            (unsigned)(uintptr_t)next_info.base_address;
        __wince_unwind_hub_debug[61] = (unsigned)next_info.region_size;
        __wince_unwind_hub_debug[62] = (unsigned)next_info.state;
        __wince_unwind_hub_debug[63] =
            (unsigned)(uintptr_t)next_info.allocation_base;
      }
    }
    uintptr_t seen[64];
    unsigned seen_count = 0;
    /* Parse the exe file once up front so the scan can filter
     * candidates by .text offset before deduplicating by base: a
     * base first seen through a non-.text word must not block a
     * later .text return address from the same image. */
    int exe_parsed = hub_parse_exe_file();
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
      if (candidate >= 0x400000 && candidate < 0x500000 &&
          __wince_unwind_hub_debug[52] == 0) {
        __wince_unwind_hub_debug[52] = (unsigned)candidate;
        __wince_unwind_hub_debug[53] = (unsigned)alloc_base;
        __wince_unwind_hub_debug[54] = (unsigned)cand_info.type;
        __wince_unwind_hub_debug[55] = (unsigned)cand_info.state;
      }
      if (candidate >= 0x40000000 && candidate < 0x42000000 &&
          __wince_unwind_hub_debug[56] == 0) {
        __wince_unwind_hub_debug[56] = (unsigned)candidate;
        __wince_unwind_hub_debug[57] = (unsigned)alloc_base;
        __wince_unwind_hub_debug[58] = (unsigned)cand_info.type;
        __wince_unwind_hub_debug[59] = (unsigned)cand_info.state;
      }
      if (alloc_base != 0 && alloc_base != own_base) {
        /* All foreign image candidate/alloc pairs at [64..79]. */
        for (unsigned k = 0; k < 8; ++k) {
          if (__wince_unwind_hub_debug[64 + k * 2] == (unsigned)candidate)
            break;
          if (__wince_unwind_hub_debug[64 + k * 2] == 0) {
            __wince_unwind_hub_debug[64 + k * 2] = (unsigned)candidate;
            __wince_unwind_hub_debug[65 + k * 2] = (unsigned)alloc_base;
            break;
          }
        }
      }
      if (alloc_base == 0 || alloc_base == own_base)
        continue;
      if (exe_parsed && candidate == alloc_base && alloc_base != own_base) {
        /* An image-base value itself on the stack (artifact44 saw
         * 0x40010000, 0x10000, 0x60000): the exe return address may
         * never appear in the scan, but its base might.  The byte
         * compare in hub_verify_exe_base protects the call. */
        void *base_fn = hub_verify_exe_base(
            alloc_base, alloc_base + hub_exe_text_va);
        if (base_fn != NULL) {
          __wince_unwind_hub_debug[3]++;
          try_hub((hub_fn)base_fn);
          if (unwind_hub != NULL)
            break;
        }
        continue;
      }
      if (exe_parsed) {
        uintptr_t off = candidate - alloc_base;
        if (off < hub_exe_text_va ||
            off - hub_exe_text_va >= hub_exe_text_vsize)
          continue;
      }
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
      /* Record distinct bases at [32..47] (artifact40: 15 verified
       * candidates, zero byte matches -- is the exe base among
       * them at all?). */
      for (unsigned k = 0; k < 16; ++k) {
        if (__wince_unwind_hub_debug[32 + k] == (unsigned)alloc_base)
          break;
        if (__wince_unwind_hub_debug[32 + k] == 0) {
          __wince_unwind_hub_debug[32 + k] = (unsigned)alloc_base;
          break;
        }
      }
      void *export_fn = hub_verify_exe_base(alloc_base, candidate);
      if (export_fn == NULL) {
        /* In-memory PE parse as a fallback for images whose header
         * page is committed (not this device, artifact39). */
        uintptr_t base = wince_pe_image_base((const void *)candidate);
        if (base != 0) {
          __wince_unwind_hub_debug[2]++;
          export_fn = wince_pe_find_export(base, "__wince_unwind_hub_v1");
        }
      }
      if (export_fn != NULL)
        __wince_unwind_hub_debug[3]++;
      try_hub((hub_fn)export_fn);
    }
  }
  if (unwind_hub == NULL && hub_parse_exe_file()) {
    /* Address-space walk: the exe return address and base never
     * appeared in the stack scan (artifact41-45: only coredll-like
     * images at 0x90000 etc.), so enumerate image allocations
     * directly and byte-verify each as the exe.  VirtualQuery
     * reports free/reserved spans as single regions, so the walk
     * steps region by region; the cap bounds loader-context cost.
     * debug[80]=regions walked, [81]=allocation bases tried,
     * [82]=last base tried, [86]=allocations recorded at [96..].
     * Every allocation is tried, not only MEM_IMAGE ones: the exe
     * allocation may report another type (see hub_verify_exe_base),
     * and the per-allocation record (base/size/type/state/fn word)
     * identifies its real placement if verification still fails. */
    __wince_unwind_hub_debug[86] = 0;
    uintptr_t addr = 0x10000;
    for (unsigned iter = 0; iter < 200000 && addr < 0x80000000u &&
                            unwind_hub == NULL;
         ++iter) {
      WINCE_MEMORY_BASIC_INFORMATION info;
      if (VirtualQuery((const void *)addr, &info, sizeof(info)) == 0) {
        addr += 0x10000;
        continue;
      }
      __wince_unwind_hub_debug[80]++;
      uintptr_t base = (uintptr_t)info.base_address;
      uintptr_t alloc = (uintptr_t)info.allocation_base;
      uintptr_t next = base + info.region_size;
      if (alloc != 0 && alloc == base && alloc != own_base) {
        __wince_unwind_hub_debug[81]++;
        __wince_unwind_hub_debug[82] = (unsigned)alloc;
        void *fn = hub_verify_exe_base(alloc, alloc + hub_exe_text_va);
        unsigned rec = __wince_unwind_hub_debug[86];
        /* Record the first few allocations plus every interesting
         * one (non-MEM_IMAGE, or fn word already matching): the
         * exe allocation is unlikely to be among the first 48 in
         * ascending order. */
        unsigned want_word = (unsigned)hub_exe_fn_bytes[0] |
                             ((unsigned)hub_exe_fn_bytes[1] << 8) |
                             ((unsigned)hub_exe_fn_bytes[2] << 16) |
                             ((unsigned)hub_exe_fn_bytes[3] << 24);
        if (rec < 48 && (rec < 16 || info.type != 0x1000000u ||
                         hub_last_fn_word == want_word)) {
          unsigned *slot = (unsigned *)&__wince_unwind_hub_debug[96 + rec * 5];
          slot[0] = (unsigned)alloc;
          slot[1] = (unsigned)info.region_size;
          slot[2] = (unsigned)info.type;
          slot[3] = (unsigned)info.state | ((unsigned)info.protect << 20);
          slot[4] = hub_last_fn_word;
          __wince_unwind_hub_debug[86] = rec + 1;
        }
        if (fn != NULL) {
          __wince_unwind_hub_debug[3]++;
          try_hub((hub_fn)fn);
        }
      }
      if (next <= addr)
        break;
      addr = next;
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
/* Hub-side lookup for foreign PCs.  Also called from crt0.c's
 * __wince_unwind_lookup on a registry miss (weak hook there):
 * a DLL link pulls crt0.o in too, and its strong lookup definition
 * wins over the weak one below, so the delegation must be
 * reachable from crt0.c as well (artifact47).  debug[87]=hub hits,
 * [88]=hub misses, [89]=last pc asked about. */
int __wince_hub_lookup_foreign(uintptr_t pc, uintptr_t *exidx_start,
                               uintptr_t *exidx_end) {
  __wince_unwind_hub_debug[89] = (unsigned)pc;
  discover_hub();
  if (unwind_hub != NULL &&
      unwind_hub->lookup(pc, exidx_start, exidx_end)) {
    __wince_unwind_hub_debug[87]++;
    return 1;
  }
  __wince_unwind_hub_debug[88]++;
  return 0;
}

__attribute__((weak)) int
__wince_unwind_lookup(uintptr_t pc, uintptr_t *exidx_start,
                      uintptr_t *exidx_end) {
  if (__wince_hub_lookup_foreign(pc, exidx_start, exidx_end))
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

/* Heap + Rust canary bridges.  The appended hub fields exist
 * only when the exe was built with them; an older exe hub (size
 * check) or no hub keeps D1 semantics (own arena, own canary).
 * discover_hub() allocates nothing (static buffers, coredll file
 * I/O), so calling it from the heap entrypoints cannot recurse
 * into the heap. */
static int heap_delegation_active(void) {
  discover_hub();
  return unwind_hub != NULL &&
         unwind_hub->size >= sizeof(__wince_unwind_hub) &&
         (unwind_hub->flags & WINCE_UNWIND_HUB_HAS_HEAP) != 0 &&
         unwind_hub->heap_alloc != NULL &&
         unwind_hub->heap_realloc != NULL &&
         unwind_hub->heap_free != NULL &&
         unwind_hub->heap_usable_size != NULL;
}

int __wince_heap_alloc_delegate(size_t size, size_t alignment,
                                void **out) {
  if (!heap_delegation_active())
    return 0;
  return unwind_hub->heap_alloc(size, alignment, out);
}

int __wince_heap_realloc_delegate(void *ptr, size_t size, void **out) {
  if (!heap_delegation_active())
    return 0;
  return unwind_hub->heap_realloc(ptr, size, out);
}

int __wince_heap_free_delegate(void *ptr) {
  if (!heap_delegation_active())
    return 0;
  return unwind_hub->heap_free(ptr);
}

int __wince_heap_usable_delegate(const void *ptr, size_t *out) {
  if (!heap_delegation_active())
    return 0;
  return unwind_hub->heap_usable_size(ptr, out);
}

/* Strong definition: wins over crt0.c's weak exe-token accessor
 * when a DLL link pulls both objects in.  NULL (no hub, or an
 * exe hub without the appended fields) tells std to keep its
 * per-image canary. */
const void *__wince_rust_canary(void) {
  discover_hub();
  if (unwind_hub == NULL ||
      unwind_hub->size < sizeof(__wince_unwind_hub))
    return NULL;
  return unwind_hub->rust_canary;
}

/* Panic-count bridges (strong definitions; see unwind_hub.h).
 * shared() gates the rest: no hub or an older hub without the
 * appended fields keeps std on its per-image count. */
static int panic_count_delegation_active(void) {
  discover_hub();
  return unwind_hub != NULL &&
         unwind_hub->size >= sizeof(__wince_unwind_hub) &&
         unwind_hub->panic_count_increase != NULL &&
         unwind_hub->panic_count_decrease != NULL &&
         unwind_hub->panic_count_finished_hook != NULL &&
         unwind_hub->panic_count_set_always_abort != NULL &&
         unwind_hub->panic_count_get != NULL &&
         unwind_hub->panic_count_is_zero != NULL;
}

int __wince_panic_count_shared(void) {
  return panic_count_delegation_active();
}

int __wince_panic_count_increase(int run_panic_hook) {
  return unwind_hub->panic_count_increase(run_panic_hook);
}

void __wince_panic_count_decrease(void) {
  unwind_hub->panic_count_decrease();
}

void __wince_panic_count_finished_hook(void) {
  unwind_hub->panic_count_finished_hook();
}

void __wince_panic_count_set_always_abort(void) {
  unwind_hub->panic_count_set_always_abort();
}

size_t __wince_panic_count_get(void) {
  return unwind_hub->panic_count_get();
}

int __wince_panic_count_is_zero(void) {
  return unwind_hub->panic_count_is_zero();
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

/* The loader enters DllMainCRTStartup with SP only 4-byte aligned
 * on this device (measured in PROCESS_DETACH: SP & 7 == 4 in
 * DllMain, the global destructor and the atexit handler), violating
 * the AAPCS 8-byte stack alignment compiled code assumes at public
 * interfaces.  Most code survives, but snprintf/fopen fault on
 * 8-byte accesses, which wedged FreeLibrary inside the DLL's
 * atexit handler (dll sample cross-dll2-unload, artifact49).
 * Realign SP in a naked entry shim before any C code runs, the
 * same treatment the pthread trampoline needed for CreateThread
 * entry.  Arguments arrive in r0-r2 and are preserved; r3 is the
 * scratch register. */
static BOOL dll_main_crt_startup(HINSTANCE instance, DWORD reason,
                                 void *reserved)
    __asm__("__wince_dll_main_crt_startup");
__attribute__((naked)) BOOL
DllMainCRTStartup(HINSTANCE instance, DWORD reason, void *reserved) {
  __asm__ volatile("push {r4, lr}\n"
                   "mov r4, sp\n"
                   "mov r3, sp\n"
                   "lsrs r3, r3, #3\n"
                   "lsls r3, r3, #3\n"
                   "mov sp, r3\n"
                   "bl __wince_dll_main_crt_startup\n"
                   "mov sp, r4\n"
                   "pop {r4, pc}\n");
}

__attribute__((used)) static BOOL
dll_main_crt_startup(HINSTANCE instance, DWORD reason, void *reserved) {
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
