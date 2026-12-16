//===-- unwind_hub.h - Cross-image unwind registry (stage D2) -----*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The exe is the hub for cross-DLL exceptions (design/dll.md, stage
// D2).  Every image still statically links its own libc/libc++abi/
// libunwind (the D1 contract), so no image's unwinder can see another
// image's .exidx table, and each image has its own __cxa_eh_globals
// and exception-object allocator.  D2 bridges exactly those three
// things through the exe, without a shared runtime DLL (stage D3,
// undecided):
//
//   * crt0.c (exe) owns a fixed registry table in .data and exports
//     __wince_unwind_hub_v1() via __declspec(dllexport).  The table
//     needs no libc and no initialisation -- it is zero-initialised
//     by the loader -- so a statically imported DLL can register
//     from its PROCESS_ATTACH, which runs before the exe's crt0.
//     The exe registers itself lazily on the first hub call for the
//     same reason.
//   * crt0_dll.c (DLL) discovers the hub at PROCESS_ATTACH with
//     GetModuleHandleW(NULL) + GetProcAddressA, registers its own
//     .text/.exidx ranges, and unregisters at PROCESS_DETACH after
//     its terminators have run.  If there is no hub (foreign exe,
//     -nostartfiles exe), the DLL keeps the D1 behaviour: exceptions
//     are image-local only.
//   * libunwind's findUnwindSections(), on a PC outside its own
//     .text, asks the weak symbol __wince_unwind_lookup() -- the
//     registry scan in the exe, a hub call in a DLL -- for the
//     owning image's .exidx range.  That is what lets phase 1/2
//     walk frames in other images; each frame's personality and
//     LSDA still come from that frame's own image (prel31/TARGET2
//     relative references are position independent).
//   * libc++abi delegates __cxa_get_globals and exception-object
//     allocation/free to the hub when one is present (weak symbols
//     defined by crt0_dll.c, absent in the exe).  Sharing
//     __cxa_eh_globals is what makes caught/propagating stacks,
//     rethrow (throw;) and uncaught_exceptions() coherent across
//     the boundary; allocating exception objects from the exe's
//     arena is what makes the catcher's __cxa_free_exception a
//     same-arena free instead of a cross-arena one.  Delegation is
//     only enabled when the exe itself links libc++abi (hub flags),
//     so a C-only exe hosting a C++ DLL keeps D1 semantics instead
//     of failing every throw.
//
// Heap allocation and the Rust panic canary are also delegated
// to the exe through the hub (see the appended hub fields): a
// panic payload allocated in the throwing image is freed in the
// catching image, and std's per-image canary would make every
// cross-image panic look foreign.  What D2 deliberately does
// not share (design/dll.md): fd/FILE/errno/emutls state,
// atexit registries,
// terminate/unexpected handlers (the thrower's handlers are stored
// in the exception header), and typeinfo/vtable pointer identity.
// Catch matching across images works because COFF RTTI comparison
// is name-based (_LIBCPP_TYPEINFO_COMPARISON_IMPLEMENTATION 2,
// __non_unique_impl in libc++/typeinfo); &typeid(a) == &typeid(b)
// across images remains false.
//
// All hub functions are callable in loader context and during
// unwinding: no allocation, no locks that can block (the registry
// is a fixed table claimed/published with Interlocked operations),
// no libc calls.  Registration lifetime is the registrant's
// responsibility: unregistering while another thread unwinds
// through the image is as unsafe as unloading it in that state.
//
//===----------------------------------------------------------------------===//

#ifndef _WINCE_CRT_UNWIND_HUB_H
#define _WINCE_CRT_UNWIND_HUB_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One registered image: the PC range its .exidx table covers and
 * the table itself.  All absolute addresses in the registering
 * process; the registry is per-process because it lives in the
 * exe's .data. */
typedef struct __wince_unwind_entry {
  uintptr_t text_start;
  uintptr_t text_end;
  uintptr_t exidx_start;
  uintptr_t exidx_end;
} __wince_unwind_entry;

/* Hub capability flags. */
#define WINCE_UNWIND_HUB_HAS_CXXABI                                            \
  0x1u /* exe links libc++abi:                                                 \
          eh_globals + exception                                               \
          allocation delegation                                                \
          are available */
#define WINCE_UNWIND_HUB_HAS_HEAP                                              \
  0x2u /* exe links the malloc family:                                         \
          heap delegation below is                                             \
          available */

/* The hub interface, version 1.  Function pointers, not a vtable:
 * the struct is filled in by crt0.c and never mutated after the
 * flags word is computed on first use.  Callers must check version
 * and size before using fields beyond the ones they know. */
typedef struct __wince_unwind_hub {
  uint32_t version; /* 1 */
  uint32_t size;    /* sizeof(struct __wince_unwind_hub) as built */
  uint32_t flags;   /* WINCE_UNWIND_HUB_* */

  /* Register/unregister an image.  register returns 1 on success
   * (including "already registered with identical ranges"), 0 if
   * the table is full or the entry is invalid.  unregister matches
   * on text_start and is a no-op if not present. */
  int (*register_image)(const __wince_unwind_entry *entry);
  void (*unregister_image)(const __wince_unwind_entry *entry);

  /* Find the .exidx range owning pc.  Returns 1 and fills the
   * out parameters, or 0 if no registered image owns pc (foreign
   * frame: coredll, loader, unregistered DLL). */
  int (*lookup)(uintptr_t pc, uintptr_t *exidx_start, uintptr_t *exidx_end);

  /* libc++abi delegation targets; valid only with
   * WINCE_UNWIND_HUB_HAS_CXXABI.  These call the exe's own
   * __cxa_get_globals / __cxa_allocate_exception /
   * __cxa_free_exception / dependent variants. */
  void *(*get_eh_globals)(void);
  void *(*allocate_exception)(size_t thrown_size);
  void (*free_exception)(void *thrown_object);
  void *(*allocate_dependent_exception)(void);
  void (*free_dependent_exception)(void *dependent_exception);

  /* Process-wide Rust panic canary token (appended fields; check
   * size before reading).  Every image statically links its own
   * std copy, and std identifies its own panics by the address of
   * a static canary, so a panic raised in one image looks foreign
   * to another image's catch_unwind and aborts ("Rust cannot
   * catch foreign exceptions").  The exe owns one token address;
   * every image's std asks for it through __wince_rust_canary()
   * and uses it in place of its own canary when a hub is present,
   * making the statically duplicated std copies one runtime for
   * panic identity.  NULL when unavailable. */
  const void *rust_canary;

  /* Heap delegation (valid only with WINCE_UNWIND_HUB_HAS_HEAP).
   * The panic payload and the exception object are allocated in
   * the throwing image and freed in the catching image, and in
   * general a block allocated in one image may be freed in
   * another; with per-image arenas that cross-free links a
   * foreign block into the wrong free list and corrupts both
   * heaps.  A DLL therefore allocates from the exe's heap when a
   * hub is present.  free/realloc/usable_size return 1 only when
   * the pointer belongs to the exe heap (ownership-checked in the
   * exe), so blocks allocated before hub discovery, or after
   * detach, still go to the allocating image's own heap. */
  int (*heap_alloc)(size_t size, size_t alignment, void **out);
  int (*heap_realloc)(void *ptr, size_t size, void **out);
  int (*heap_free)(void *ptr);
  int (*heap_usable_size)(const void *ptr, size_t *out);

  /* Process-wide Rust panic count (appended fields; check size
   * before reading).  std's panic_count is per-image state: the
   * throwing image increments its own count and the catching
   * image decrements its own, so a cross-image catch underflows
   * the catcher's count (setting its always-abort flag) and
   * leaves the thrower's count raised forever; the next panic
   * then aborts.  The exe owns the shared count (global plus a
   * per-thread table keyed by stack allocation, since the
   * device has no GetCurrentThreadId); every image's std
   * delegates through the __wince_panic_count_* bridges when a
   * hub is present.  increase returns 0 = proceed, 1 = always
   * abort, 2 = panic in panic hook (std MustAbort). */
  int (*panic_count_increase)(int run_panic_hook);
  void (*panic_count_decrease)(void);
  void (*panic_count_finished_hook)(void);
  void (*panic_count_set_always_abort)(void);
  size_t (*panic_count_get)(void);
  int (*panic_count_is_zero)(void);
} __wince_unwind_hub;

/* Exported by the exe (crt0.c, __declspec(dllexport)); discovered
 * by DLLs through GetProcAddressA.  Also declared here so the exe
 * side and host tests can call it directly.  The dllexport
 * attribute goes on this declaration only in the implementing TU
 * (crt0.c defines WINCE_UNWIND_HUB_IMPLEMENTATION before including
 * this header); putting it on the definition instead would be a
 * redeclaration warning, and putting it here unconditionally
 * would mark the symbol for export in DLLs that merely include
 * the header. */
#if defined(__WINCE__) && defined(WINCE_UNWIND_HUB_IMPLEMENTATION)
__declspec(dllexport)
#endif
const __wince_unwind_hub *__wince_unwind_hub_v1(void);

/* Weak-symbol bridge used by libunwind: defined by crt0.c (scan
 * the registry) and by crt0_dll.c (forward to the hub, if any).
 * Returns 1 and fills the out parameters when a registered image
 * owns pc. */
int __wince_unwind_lookup(uintptr_t pc, uintptr_t *exidx_start,
                          uintptr_t *exidx_end);

/* Weak-symbol bridges used by libc++abi: defined only by
 * crt0_dll.c.  Each returns 1 when the operation was delegated to
 * the hub (result in *out where applicable), 0 when there is no
 * hub delegation and the caller must use its own image's runtime.
 * kind: 0 = primary exception, 1 = dependent exception. */
int __wince_eh_globals_delegate(void **out);
int __wince_eh_allocate_delegate(int kind, size_t thrown_size, void **out);
int __wince_eh_free_delegate(int kind, void *object);

/* Weak-symbol bridges used by the WinCE heap backing
 * (libc/src/__support/OSUtil/wince/heap.cpp): defined only by
 * crt0_dll.c.  Each returns 1 when the operation was delegated to
 * the exe heap, 0 when there is no hub heap or the pointer is not
 * exe-heap-owned and the caller must use its own image's heap. */
int __wince_heap_alloc_delegate(size_t size, size_t alignment, void **out);
int __wince_heap_realloc_delegate(void *ptr, size_t size, void **out);
int __wince_heap_free_delegate(void *ptr);
int __wince_heap_usable_delegate(const void *ptr, size_t *out);

/* Process-wide Rust panic canary token: defined weak by crt0.c
 * (the exe's own token) and strong by crt0_dll.c (the exe hub's
 * token, or NULL when no hub is present).  Rust std on WinCE
 * calls this instead of using its per-image canary address;
 * NULL means keep the per-image canary (D1 semantics: panics
 * from another image are foreign and abort, as upstream). */
const void *__wince_rust_canary(void);

/* Panic-count bridges used by Rust std on WinCE: defined weak by
 * crt0.c (the exe's shared state) and strong by crt0_dll.c
 * (forward to the exe hub).  __wince_panic_count_shared returns
 * 1 when the shared state is reachable; 0 tells std to use its
 * per-image count (D1 semantics).  The other bridges are only
 * called when shared() returned 1. */
int __wince_panic_count_shared(void);
int __wince_panic_count_increase(int run_panic_hook);
void __wince_panic_count_decrease(void);
void __wince_panic_count_finished_hook(void);
void __wince_panic_count_set_always_abort(void);
size_t __wince_panic_count_get(void);
int __wince_panic_count_is_zero(void);

/* Registration state of this image, for diagnostics/tests:
 * defined by crt0_dll.c (0 = no hub, 1 = registered with hub,
 * 2 = registered and libc++abi delegation active); the exe does
 * not define it. */
extern volatile int __wince_unwind_hub_state;

#ifdef __cplusplus
}
#endif

#endif /* _WINCE_CRT_UNWIND_HUB_H */
