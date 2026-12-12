//===-- delayimp.c - delay-load helper (__delayLoadHelper2) -------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Runtime half of delay-load for WinCE (design/compiler-gaps.md
// chapter 1, design/delayload.md).  LLD emits, per delay-loaded DLL,
// a descriptor in .didat (merged into .rdata), a delay IAT in .data
// whose slots initially point at per-function ARM thunks, and a
// per-DLL tail-merge that calls __delayLoadHelper2(descriptor,
// &iat_slot) on first use.  This file is that helper; it lives in
// libwince-crt.a, so programs that do not delay-load anything never
// pull it in (LLD only demands the symbol when /delayload /
// --delayload= is given).
//
// Contract, from the generated code's point of view:
//   * Resolve the function named by the INT entry that corresponds
//     to *ppfnIATEntry, store its address into *ppfnIATEntry, and
//     return it.  The tail-merge then tail-jumps to it with the
//     original argument registers restored, so from the caller's
//     side the first call is indistinguishable from later ones.
//   * Never throw and never return an error: there is no error
//     channel in a tail jump, and the tail-merge frame has no
//     .exidx entry, so an exception could not unwind across it
//     anyway.  On failure the weak __wince_delay_load_failure hook
//     (if the program defines one) is called for diagnostics, then
//     abort() runs.  The hook must return normally -- longjmp out
//     of it would abandon the resolver lock below -- and must not
//     call delay-loaded functions itself.
//   * Preserve GetLastError across a successful resolution:
//     LoadLibraryW/GetProcAddress* are allowed to clobber it, but
//     the caller's first call must observe the same error state as
//     a direct call would have left before entry.
//
// Descriptor layout is the 8-word delay import directory entry LLD
// writes (llvm/include/llvm/Object/COFF.h
// delay_import_directory_table_entry): Attributes bit 0 set means
// the Name/ModuleHandle/DelayImportAddressTable/
// DelayImportNameTable fields are RVAs from __ImageBase (what LLD
// emits); clear means they are already virtual addresses.  Both are
// accepted.  BoundDelayImportTable/UnloadDelayImportTable/TimeStamp
// are ignored: there is no unload support (__FUnloadDelayLoadedDLL2
// equivalent) in this implementation, the module handle is kept for
// the life of the process, and that is a documented limitation.
//
// Whether the CE loader itself looks at the delay import directory
// at all is unmeasured (design/delayload.md); this helper assumes
// it does not bind anything, which is the only assumption under
// which delay-load means anything.  If the loader pre-loads the DLL
// or pre-fills slots, resolution here is still correct, just less
// lazy -- the delay-run sample records markers that distinguish
// the cases.
//
// First call from a DllMain / static initializer would call
// LoadLibraryW in loader context; how restricted that is on CE is
// unmeasured, so it is a documented constraint, not a supported
// path (same caveat as desktop delay-load).  Likewise, the loaded
// DLL's initialisers must not call back into delay-loaded
// functions of this image: resolution holds the lock across
// LoadLibraryW (there is no thread-id API on this device to make
// it recursive with), so a callback would deadlock.
//
//===----------------------------------------------------------------------===//

#include "utfconv.h"
#include "wince_api.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

/* Linker-synthesised image base symbol (LLD COFF Driver.cpp); its
 * address is the base the descriptor RVAs are relative to.  In a
 * DLL this is that DLL's base, which is what we want: descriptor
 * and helper always live in the same image. */
extern char __ImageBase;

/* Optional program-defined failure hook.  Weak, like main/WinMain
 * in crt0.c: undefined resolves to NULL instead of failing the
 * link.  dll_name is the descriptor's ASCII DLL name; func_name is
 * the import name, or NULL for an ordinal import (ordinal then
 * holds the ordinal, otherwise 0); error is GetLastError captured
 * at the failure point.  Called with the resolver lock held; see
 * the contract above. */
extern void __wince_delay_load_failure(const char *dll_name,
                                       const char *func_name,
                                       unsigned ordinal,
                                       unsigned long error)
    __attribute__((weak));

struct delay_descriptor {
  uint32_t attributes;
  uint32_t name;          /* RVA/VA of ASCII DLL name */
  uint32_t module_handle; /* RVA/VA of HMODULE slot (.data) */
  uint32_t iat;           /* RVA/VA of delay IAT (function pointers) */
  uint32_t int_table;     /* RVA/VA of delay INT (ordinal/name entries) */
  uint32_t bound_iat;     /* ignored */
  uint32_t unload_iat;    /* ignored */
  uint32_t timestamp;     /* ignored */
};

/* One resolver lock for all delay-loaded DLLs.  Resolution is a
 * once-per-function event, so a single spin lock is plenty; it
 * exists so concurrent first calls cannot double-LoadLibrary
 * (leaking a reference count) or race the slot store.  The lock
 * word is plain .bss -- no initialisation order to get wrong, and
 * usable before crt0 has run anything, which matters because a
 * static initializer could in principle be the first caller. */
static volatile int32_t delay_lock;

static void delay_lock_acquire(void) {
  unsigned spins = 0;
  while (InterlockedCompareExchange(&delay_lock, 1, 0) != 0) {
    /* Bounded spin, then yield the timeslice: the holder is doing
     * LoadLibraryW, which can take a while and may need other
     * threads (the loaded DLL's initialisers) to make progress. */
    if (++spins >= 64) {
      Sleep(1);
      spins = 0;
    }
  }
}

static void delay_lock_release(void) {
  /* InterlockedExchange is a full barrier on this target family;
   * the slot store above must be visible before the lock drops. */
  InterlockedExchange(&delay_lock, 0);
}

/* DLL names in descriptors are ASCII ("ws2.dll").  Convert with a
 * fixed stack buffer: no malloc, so resolution works even if the
 * heap is not up yet, and an over-long name is a clean failure
 * rather than a truncation that loads the wrong DLL. */
#define DELAY_MAX_DLL_NAME 128

static HMODULE load_delay_dll(const char *name) {
  uint16_t wide[DELAY_MAX_DLL_NAME];
  size_t units = __wince_utf8_to_utf16_len(name);
  if (units == 0 || units >= DELAY_MAX_DLL_NAME)
    return NULL;
  __wince_utf8_to_utf16(wide, DELAY_MAX_DLL_NAME, name);
  return LoadLibraryW(wide);
}

void *__delayLoadHelper2(const struct delay_descriptor *desc,
                         void **ppfn_iat_entry) {
  const DWORD saved_error = GetLastError();
  const uintptr_t base =
      (desc->attributes & 1u) ? (uintptr_t)&__ImageBase : 0;
  const char *dll_name = (const char *)(base + desc->name);
  HMODULE *module_slot = (HMODULE *)(base + desc->module_handle);
  void **iat = (void **)(base + desc->iat);
  const uint32_t *int_table = (const uint32_t *)(base + desc->int_table);

  /* The tail-merge hands us the slot address; the INT entry with
   * the same index names the function.  A slot outside the IAT
   * means the descriptor and the thunk disagree -- nothing sane
   * can be resolved, so fail through the same path as a load
   * failure (index -1, no name). */
  ptrdiff_t index = ppfn_iat_entry - iat;
  const char *func_name = NULL;
  unsigned ordinal = 0;
  int malformed = 0;
  /* Bound the index by the INT terminator before trusting it, so a
   * descriptor/thunk mismatch fails cleanly instead of reading
   * past the table.  The cap only guards against a corrupt table
   * with no terminator; real tables are far smaller. */
  size_t count = 0;
  while (count < 65536 && int_table[count] != 0)
    ++count;
  if (index < 0 || (size_t)index >= count) {
    malformed = 1;
  } else {
    uint32_t entry = int_table[index];
    if (entry & 0x80000000u) {
      ordinal = entry & 0xffffu;
    } else {
      /* Hint/name entry: 2-byte hint, then the ASCII name.  The
       * hint is a starting guess for the export search; we have no
       * use for it, GetProcAddressA does its own lookup. */
      func_name = (const char *)(base + entry + 2);
    }
  }

  void *resolved = NULL;
  DWORD failure_error = 0;

  delay_lock_acquire();
  if (malformed) {
    failure_error = WINCE_ERROR_INVALID_PARAMETER;
  } else {
    /* Another thread may have resolved this slot while we waited
     * for the lock.  The slot then no longer points at a thunk in
     * this image... but distinguishing "thunk in this image" from
     * "function in a DLL that happens to be mapped nearby" needs
     * the thunk address, which we do not have.  Re-resolving is
     * idempotent (same module slot, same GetProcAddress result),
     * so simply resolve again; the lock keeps LoadLibraryW's
     * reference count exact. */
    HMODULE module = *module_slot;
    if (module == NULL) {
      module = load_delay_dll(dll_name);
      if (module == NULL)
        failure_error = GetLastError();
      else
        *module_slot = module;
    }
    if (module != NULL) {
      if (func_name != NULL) {
        resolved = GetProcAddressA(module, func_name);
      } else {
        /* Ordinal form: the ordinal itself, cast to a pointer.
         * Same form posix.c's dlsym("#<n>") uses on this device. */
        resolved = GetProcAddressW(
            module, (const WCHAR *)(uintptr_t)ordinal);
      }
      if (resolved == NULL)
        failure_error = GetLastError();
    }
    if (resolved != NULL)
      *ppfn_iat_entry = resolved;
  }
  if (resolved == NULL) {
    /* Hook under the lock, by contract: it is a last-chance
     * diagnostic (write the result file, flush), and abort()
     * follows immediately, so holding the lock costs nothing and
     * keeps concurrent failures from interleaving diagnostics. */
    if (__wince_delay_load_failure != NULL)
      __wince_delay_load_failure(dll_name, func_name, ordinal,
                                 (unsigned long)failure_error);
    delay_lock_release();
    abort();
  }
  delay_lock_release();

  SetLastError(saved_error);
  return resolved;
}
