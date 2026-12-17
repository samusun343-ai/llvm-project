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
#define WINCE_UNWIND_HUB_IMPLEMENTATION
#include "unwind_hub.h"
#include "wince_api.h"
#include "unwind_pe.h"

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

/* -1 = no table, 0 = present but unsorted, 1 = present and sorted.
 * Weak definition: crt0_dll.c defines it too, and a link that pulls
 * both objects into one image must not duplicate-symbol. */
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

/* --- Cross-image unwind hub (stage D2, unwind_hub.h) ---
 * The exe owns the registry of .text/.exidx ranges for itself and
 * every self-built DLL in the process.  The table is plain .data:
 * zero-initialised by the loader, no libc, no constructor, so a
 * statically imported DLL registering from PROCESS_ATTACH -- before
 * this crt0 has run at all -- works, and lookup during unwinding
 * never allocates or blocks.  Slots are claimed/published/retired
 * with Interlocked operations; a lookup that races registration
 * either sees the whole published entry or none of it, and a
 * lookup that races unregistration revalidates the slot state
 * after reading the fields.  Unloading a DLL while another thread
 * unwinds through it remains unsafe for the usual reason (the
 * frames themselves are in the unloading image), registry or not.
 *
 * __wince_unwind_hub_v1 is dllexport'ed from the exe.  That is
 * the only new export an exe gains; user code does not call it.
 * DLLs cannot reach it through GetModuleHandleW(NULL) +
 * GetProcAddressA on CE (measured, unwind_pe.h); they discover it
 * by scanning the stack for a foreign return address and parsing
 * that image's export directory (crt0_dll.c), and unwind-table
 * lookup falls back to PE section parsing in both images, so
 * registration is an optimisation, not a requirement. */

extern const char __wince_text_start[] __attribute__((weak));
extern const char __wince_text_end[] __attribute__((weak));

#define WINCE_UNWIND_REGISTRY_SLOTS 64
#define WINCE_SLOT_EMPTY 0
#define WINCE_SLOT_CLAIMED 1
#define WINCE_SLOT_PUBLISHED 2
#define WINCE_SLOT_RETIRING 3

typedef struct unwind_slot {
  volatile int32_t state;
  __wince_unwind_entry entry;
} unwind_slot;

static unwind_slot unwind_registry[WINCE_UNWIND_REGISTRY_SLOTS];

static int entry_valid(const __wince_unwind_entry *entry) {
  return entry != NULL && entry->text_start < entry->text_end &&
         entry->exidx_start < entry->exidx_end &&
         ((entry->exidx_end - entry->exidx_start) % 8) == 0;
}

static int hub_register_image(const __wince_unwind_entry *entry) {
  if (!entry_valid(entry))
    return 0;
  for (int i = 0; i < WINCE_UNWIND_REGISTRY_SLOTS; ++i) {
    unwind_slot *slot = &unwind_registry[i];
    if (slot->state == WINCE_SLOT_PUBLISHED &&
        slot->entry.text_start == entry->text_start &&
        slot->entry.text_end == entry->text_end &&
        slot->entry.exidx_start == entry->exidx_start &&
        slot->entry.exidx_end == entry->exidx_end)
      return 1; /* identical re-registration (reload at same base) */
  }
  for (int i = 0; i < WINCE_UNWIND_REGISTRY_SLOTS; ++i) {
    unwind_slot *slot = &unwind_registry[i];
    if (InterlockedCompareExchange(&slot->state, WINCE_SLOT_CLAIMED,
                                   WINCE_SLOT_EMPTY) != WINCE_SLOT_EMPTY)
      continue;
    slot->entry = *entry;
    __sync_synchronize(); /* fields visible before the publish */
    InterlockedExchange(&slot->state, WINCE_SLOT_PUBLISHED);
    return 1;
  }
  return 0; /* table full */
}

static void hub_unregister_image(const __wince_unwind_entry *entry) {
  if (entry == NULL)
    return;
  for (int i = 0; i < WINCE_UNWIND_REGISTRY_SLOTS; ++i) {
    unwind_slot *slot = &unwind_registry[i];
    if (slot->state != WINCE_SLOT_PUBLISHED ||
        slot->entry.text_start != entry->text_start)
      continue;
    if (InterlockedCompareExchange(&slot->state, WINCE_SLOT_RETIRING,
                                   WINCE_SLOT_PUBLISHED) !=
        WINCE_SLOT_PUBLISHED)
      continue;
    __sync_synchronize();
    slot->entry.text_start = slot->entry.text_end = 0;
    slot->entry.exidx_start = slot->entry.exidx_end = 0;
    __sync_synchronize();
    InterlockedExchange(&slot->state, WINCE_SLOT_EMPTY);
  }
}

/* Foreign-image lookup hook, defined by crt0_dll.c when this object
 * is linked into a DLL: artifact47 measured that a DLL link pulls
 * crt0.o in as well (the DLL even exports __wince_unwind_hub_v1),
 * so this strong definition wins over crt0_dll.c's weak bridge and
 * the DLL-local registry -- empty, since nothing registers into it
 * -- plus the PE-header fallback (exe header page unreadable,
 * artifact39) left every exe frame unfindable: cross-image throws
 * wedged in terminate even with hub_state=2.  On a registry miss,
 * delegate to the discovered exe hub through this hook.  Weak: an
 * exe link has no crt0_dll.o and the reference resolves to NULL
 * without extracting it from the archive. */
extern int __wince_hub_lookup_foreign(uintptr_t pc, uintptr_t *exidx_start,
                                      uintptr_t *exidx_end)
    __attribute__((weak));

int __wince_unwind_lookup(uintptr_t pc, uintptr_t *exidx_start,
                          uintptr_t *exidx_end) {
  for (int i = 0; i < WINCE_UNWIND_REGISTRY_SLOTS; ++i) {
    unwind_slot *slot = &unwind_registry[i];
    if (slot->state != WINCE_SLOT_PUBLISHED)
      continue;
    __wince_unwind_entry entry = slot->entry;
    __sync_synchronize();
    if (slot->state != WINCE_SLOT_PUBLISHED ||
        slot->entry.text_start != entry.text_start)
      continue; /* retired/reused while reading */
    if (pc >= entry.text_start && pc < entry.text_end) {
      if (exidx_start != NULL)
        *exidx_start = entry.exidx_start;
      if (exidx_end != NULL)
        *exidx_end = entry.exidx_end;
      return 1;
    }
  }
  /* Registry miss: in a DLL link, ask the discovered exe hub
   * (which holds every registered image, exe included). */
  if (__wince_hub_lookup_foreign != NULL &&
      __wince_hub_lookup_foreign(pc, exidx_start, exidx_end))
    return 1;
  /* The owning image may never have registered (hub discovery
   * through the module APIs does not work on CE, unwind_pe.h).
   * Its .exidx range may still be derivable from the PE headers
   * at its allocation base. */
  return wince_pe_exidx_for_pc(pc, exidx_start, exidx_end);
}

/* The exe registers itself lazily: a statically imported DLL's
 * PROCESS_ATTACH (and any throw from its initialisers that reaches
 * exe frames) happens before __wince_crt_startup, so self
 * registration cannot wait for crt0.  Every hub entry point calls
 * this first; the CAS makes it once-only. */
static volatile int32_t hub_self_registered;

static void hub_ensure_self_registered(void) {
  if (hub_self_registered != 0)
    return;
  if (InterlockedCompareExchange(&hub_self_registered, 1, 0) != 0)
    return;
  if (__wince_text_start == NULL || __exidx_start == NULL)
    return; /* no unwind table in this exe; DLLs still register */
  __wince_unwind_entry self;
  self.text_start = (uintptr_t)__wince_text_start;
  self.text_end = (uintptr_t)__wince_text_end;
  self.exidx_start = (uintptr_t)__exidx_start;
  self.exidx_end = (uintptr_t)__exidx_end;
  (void)hub_register_image(&self);
}

static int hub_register_and_ensure(const __wince_unwind_entry *entry) {
  hub_ensure_self_registered();
  return hub_register_image(entry);
}

static int hub_lookup_and_ensure(uintptr_t pc, uintptr_t *exidx_start,
                                 uintptr_t *exidx_end) {
  hub_ensure_self_registered();
  return __wince_unwind_lookup(pc, exidx_start, exidx_end);
}

/* libc++abi delegation targets.  Weak: a C-only exe has no
 * libc++abi, the hub then reports no HAS_CXXABI flag and DLLs keep
 * their own eh_globals/allocator (D1 semantics) instead of
 * delegating into wrappers that cannot work. */
extern void *__cxa_get_globals(void) __attribute__((weak));
extern void *__cxa_allocate_exception(size_t thrown_size) __attribute__((weak));
extern void __cxa_free_exception(void *thrown_object) __attribute__((weak));
extern void *__cxa_allocate_dependent_exception(void) __attribute__((weak));
extern void __cxa_free_dependent_exception(void *dependent_exception)
    __attribute__((weak));

static void *hub_get_eh_globals(void) {
  return __cxa_get_globals != NULL ? __cxa_get_globals() : NULL;
}
static void *hub_allocate_exception(size_t thrown_size) {
  return __cxa_allocate_exception != NULL
             ? __cxa_allocate_exception(thrown_size)
             : NULL;
}
static void hub_free_exception(void *thrown_object) {
  if (__cxa_free_exception != NULL)
    __cxa_free_exception(thrown_object);
}
static void *hub_allocate_dependent_exception(void) {
  return __cxa_allocate_dependent_exception != NULL
             ? __cxa_allocate_dependent_exception()
             : NULL;
}
static void hub_free_dependent_exception(void *dependent_exception) {
  if (__cxa_free_dependent_exception != NULL)
    __cxa_free_dependent_exception(dependent_exception);
}

/* Process-wide Rust panic canary token: the address is the
 * identity, the byte is never read.  Weak definition of the
 * std-facing accessor: crt0_dll.c's strong definition (hub
 * token or NULL) wins in a DLL link that also pulls this object
 * in, exactly like __wince_unwind_lookup. */
static const char hub_rust_canary_token;

__attribute__((weak)) const void *__wince_rust_canary(void) {
  return &hub_rust_canary_token;
}

/* Heap delegation targets.  Weak: an exe that does not link the
 * malloc family reports no HAS_HEAP flag and DLLs keep their own
 * arenas (D1 semantics).  __wince_heap_owns is the ownership
 * check in the heap backing; free/realloc/usable_size delegate
 * only for pointers this exe's heap owns, so a DLL block
 * allocated before hub discovery is never freed into this heap. */
/* All heap entrypoints go through heap-TU wrappers, never weak
 * references to the public malloc/free/realloc/memalign names:
 * in COFF/LLD a weak reference creates a weak-external definition
 * that satisfies the symbol, so the archive member defining
 * malloc is never extracted and strong references elsewhere in
 * the program bind to address 0.  The private wrappers live in
 * the heap TU, which a strong malloc reference pulls in; an exe
 * that never allocates keeps them null and reports no HAS_HEAP. */
extern void *__wince_heap_malloc(size_t size) __attribute__((weak));
extern void *__wince_heap_realloc(void *ptr, size_t size)
    __attribute__((weak));
extern void __wince_heap_free(void *ptr) __attribute__((weak));
extern void *__wince_heap_alloc_aligned(size_t alignment, size_t size)
    __attribute__((weak));
extern size_t __wince_heap_usable(const void *ptr)
    __attribute__((weak));
extern int __wince_heap_owns(const void *ptr) __attribute__((weak));

static int hub_heap_alloc(size_t size, size_t alignment, void **out) {
  if (__wince_heap_malloc == NULL || __wince_heap_alloc_aligned == NULL)
    return 0;
  *out = alignment <= 8 ? __wince_heap_malloc(size)
                        : __wince_heap_alloc_aligned(alignment, size);
  return 1; /* NULL out = allocation failure */
}

static int hub_heap_realloc(void *ptr, size_t size, void **out) {
  if (__wince_heap_realloc == NULL || __wince_heap_owns == NULL ||
      !__wince_heap_owns(ptr))
    return 0;
  *out = __wince_heap_realloc(ptr, size);
  return 1;
}

static int hub_heap_free(void *ptr) {
  if (__wince_heap_free == NULL || __wince_heap_owns == NULL ||
      !__wince_heap_owns(ptr))
    return 0;
  __wince_heap_free(ptr);
  return 1;
}

static int hub_heap_usable_size(const void *ptr, size_t *out) {
  if (__wince_heap_usable == NULL || __wince_heap_owns == NULL ||
      !__wince_heap_owns(ptr))
    return 0;
  *out = __wince_heap_usable(ptr);
  return 1;
}

/* Process-wide Rust panic count (unwind_hub.h).  Mirrors std's
 * panic_count semantics: a global count with an always-abort
 * flag in the top bit, plus per-thread (count, in_panic_hook).
 * The device has no GetCurrentThreadId, so threads are keyed by
 * the allocation base of the current stack (VirtualQuery on a
 * stack address, the same identity the pthread layer uses for
 * stack extent).  A slot is claimed on first use and kept; a
 * later thread reusing the same stack allocation inherits a
 * zeroed count as long as the previous thread's panics were all
 * caught (an uncaught panic ends the process anyway).  All
 * operations run under a spin lock: panic paths must not
 * allocate or block on a contended critical section owned by a
 * panicking thread, and the table walk is bounded. */
#define WINCE_PANIC_COUNT_SLOTS 64
#define WINCE_PANIC_ALWAYS_ABORT ((size_t)1 << (sizeof(size_t) * 8 - 1))

typedef struct panic_count_slot {
  uintptr_t stack_base; /* 0 = empty */
  size_t count;
  int in_hook;
} panic_count_slot;

static panic_count_slot panic_count_slots[WINCE_PANIC_COUNT_SLOTS];
static volatile size_t panic_count_global;
static volatile int32_t panic_count_lock_state;

static void panic_count_lock(void) {
  while (InterlockedCompareExchange(&panic_count_lock_state, 1, 0) != 0) {
    /* spin: critical sections are a bounded table walk */
  }
}

static void panic_count_unlock(void) {
  InterlockedExchange(&panic_count_lock_state, 0);
}

static uintptr_t panic_count_stack_base(void) {
  char marker = 0;
  WINCE_MEMORY_BASIC_INFORMATION info;
  if (VirtualQuery(&marker, &info, sizeof(info)) != 0 &&
      info.allocation_base != NULL)
    return (uintptr_t)info.allocation_base;
  /* Fallback identity: the stack address rounded to 64KiB.  Two
   * threads could collide only if their stacks share that span,
   * which the allocation layout does not produce in practice. */
  return (uintptr_t)&marker & ~(uintptr_t)0xffff;
}

/* Caller holds the lock.  Returns NULL only when the table is
 * full (more than 64 threads panicked); callers then fall back
 * to global-count-only behaviour for that thread. */
static panic_count_slot *panic_count_slot_for(uintptr_t stack_base) {
  panic_count_slot *empty = NULL;
  for (int i = 0; i < WINCE_PANIC_COUNT_SLOTS; ++i) {
    panic_count_slot *slot = &panic_count_slots[i];
    if (slot->stack_base == stack_base)
      return slot;
    if (slot->stack_base == 0 && empty == NULL)
      empty = slot;
  }
  if (empty != NULL) {
    empty->stack_base = stack_base;
    empty->count = 0;
    empty->in_hook = 0;
  }
  return empty;
}

static int hub_panic_count_increase(int run_panic_hook) {
  size_t global_before =
      (size_t)InterlockedIncrement((volatile int32_t *)&panic_count_global) -
      1;
  if (global_before & WINCE_PANIC_ALWAYS_ABORT)
    return 1; /* always abort; do not touch per-thread state */
  uintptr_t stack_base = panic_count_stack_base();
  panic_count_lock();
  panic_count_slot *slot = panic_count_slot_for(stack_base);
  int result = 0;
  if (slot != NULL) {
    if (slot->in_hook)
      result = 2; /* panic in panic hook */
    else {
      slot->count += 1;
      slot->in_hook = run_panic_hook;
    }
  }
  panic_count_unlock();
  return result;
}

static void hub_panic_count_decrease(void) {
  InterlockedDecrement((volatile int32_t *)&panic_count_global);
  uintptr_t stack_base = panic_count_stack_base();
  panic_count_lock();
  panic_count_slot *slot = panic_count_slot_for(stack_base);
  if (slot != NULL) {
    if (slot->count != 0)
      slot->count -= 1;
    slot->in_hook = 0;
  }
  panic_count_unlock();
}

static void hub_panic_count_finished_hook(void) {
  uintptr_t stack_base = panic_count_stack_base();
  panic_count_lock();
  panic_count_slot *slot = panic_count_slot_for(stack_base);
  if (slot != NULL)
    slot->in_hook = 0;
  panic_count_unlock();
}

static void hub_panic_count_set_always_abort(void) {
  panic_count_lock();
  panic_count_global |= WINCE_PANIC_ALWAYS_ABORT;
  panic_count_unlock();
}

static size_t hub_panic_count_get(void) {
  uintptr_t stack_base = panic_count_stack_base();
  panic_count_lock();
  panic_count_slot *slot = panic_count_slot_for(stack_base);
  size_t count = slot != NULL ? slot->count : 0;
  panic_count_unlock();
  return count;
}

static int hub_panic_count_is_zero(void) {
  if ((panic_count_global & ~WINCE_PANIC_ALWAYS_ABORT) == 0)
    return 1; /* fast path, same invariant as std */
  return hub_panic_count_get() == 0;
}

/* Weak std-facing bridges: crt0_dll.c's strong definitions
 * (forwarding to this hub) win in a DLL link. */
__attribute__((weak)) int __wince_panic_count_shared(void) { return 1; }

__attribute__((weak)) int __wince_panic_count_increase(int run_panic_hook) {
  return hub_panic_count_increase(run_panic_hook);
}

__attribute__((weak)) void __wince_panic_count_decrease(void) {
  hub_panic_count_decrease();
}

__attribute__((weak)) void __wince_panic_count_finished_hook(void) {
  hub_panic_count_finished_hook();
}

__attribute__((weak)) void __wince_panic_count_set_always_abort(void) {
  hub_panic_count_set_always_abort();
}

__attribute__((weak)) size_t __wince_panic_count_get(void) {
  return hub_panic_count_get();
}

__attribute__((weak)) int __wince_panic_count_is_zero(void) {
  return hub_panic_count_is_zero();
}

static __wince_unwind_hub unwind_hub = {
    1, /* version */
    sizeof(__wince_unwind_hub),
    0, /* flags, computed on first hub call */
    hub_register_and_ensure,
    hub_unregister_image,
    hub_lookup_and_ensure,
    hub_get_eh_globals,
    hub_allocate_exception,
    hub_free_exception,
    hub_allocate_dependent_exception,
    hub_free_dependent_exception,
    &hub_rust_canary_token,
    hub_heap_alloc,
    hub_heap_realloc,
    hub_heap_free,
    hub_heap_usable_size,
    hub_panic_count_increase,
    hub_panic_count_decrease,
    hub_panic_count_finished_hook,
    hub_panic_count_set_always_abort,
    hub_panic_count_get,
    hub_panic_count_is_zero,
};

const __wince_unwind_hub *__wince_unwind_hub_v1(void) {
  hub_ensure_self_registered();
  if (__cxa_get_globals != NULL && __cxa_allocate_exception != NULL &&
      __cxa_free_exception != NULL &&
      __cxa_allocate_dependent_exception != NULL &&
      __cxa_free_dependent_exception != NULL)
    unwind_hub.flags |= WINCE_UNWIND_HUB_HAS_CXXABI;
  if (__wince_heap_malloc != NULL && __wince_heap_realloc != NULL &&
      __wince_heap_free != NULL &&
      __wince_heap_alloc_aligned != NULL && __wince_heap_usable != NULL &&
      __wince_heap_owns != NULL)
    unwind_hub.flags |= WINCE_UNWIND_HUB_HAS_HEAP;
  return &unwind_hub;
}

/* User entry points. Both are weak: a program defines exactly one
 * of them, and the other must resolve to NULL instead of failing
 * the link. Verified with host clang/lld on COFF-ARM: an undefined
 * weak function reference links and its .refptr slot is zero. */
extern int main(int argc, char **argv, char **envp) __attribute__((weak));
extern int WinMain(HINSTANCE instance, HINSTANCE prev_instance,
                   uint16_t *cmd_line, int cmd_show) __attribute__((weak));

/* SW_SHOWDEFAULT value from the Win32 contract. */
#define WINCE_SW_SHOWDEFAULT 10

int __wince_crt_startup(int winmain_mode) {
  check_exidx();
  /* Register this image's .exidx with the unwind hub before any
   * initialiser can throw across a DLL boundary (D2).  Statically
   * imported DLLs may already have registered themselves -- and
   * triggered this same lazy self-registration -- during their
   * PROCESS_ATTACH, which precedes crt0. */
  hub_ensure_self_registered();

  /* argv first: __wince_build_argv needs malloc (which needs no libc
   * init beyond its own lazy arena), and libc init wants the module
   * path for the initial emulated cwd. */
  char module_path[1024];
  int argc = 0;
  char **argv = NULL;
  module_path[0] = '\0';
  int argv_rc =
      __wince_build_argv(&argc, &argv, module_path, sizeof(module_path));

  __wince_libc_init(module_path);

  int rc = run_int_inits(&__xi_a + 1, &__xi_z);
  if (rc != 0) {
    __wince_libc_fini();
    return rc;
  }
  run_void_fns(&__xc_a + 1, &__xc_z);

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
