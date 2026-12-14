//===-- msvc_init_thread_stubs.cpp - nostdlib stubs -------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Stubs closing the -nostdlib link of
// build-msvc-init-thread.sh: heap, per-control emutls (the
// runtime's _Init_thread_epoch and the exception runtime's
// per-thread globals are distinct controls and must not share
// storage), libunwind entry points, and the coredll
// synchronization imports msvc_init_thread.cpp references
// through __imp_ pointers.  The synchronization fakes are
// single-threaded (the smoke exe is link/PE-checked in CI and
// the protocol logic is host-verified with real threads; the
// on-device multi-threaded check is the sysroot sample).
// In a sysroot link all of this comes from libc, libunwind,
// compiler-rt and the coredll import library.
//
//===----------------------------------------------------------------------===//

extern "C" void abort() {
  for (;;) {
  }
}

static char heap[16384];
static unsigned heap_used;

extern "C" void *malloc(__SIZE_TYPE__ size) {
  size = (size + 15) & ~static_cast<__SIZE_TYPE__>(15);
  if (size > sizeof(heap) - heap_used)
    return nullptr;
  void *p = heap + heap_used;
  heap_used += static_cast<unsigned>(size);
  return p;
}
extern "C" void free(void *) {}
extern "C" __SIZE_TYPE__ strlen(const char *s) {
  __SIZE_TYPE__ n = 0;
  while (s[n])
    ++n;
  return n;
}
extern "C" void *memcpy(void *dst, const void *src, __SIZE_TYPE__ n) {
  char *d = static_cast<char *>(dst);
  const char *s = static_cast<const char *>(src);
  while (n--)
    *d++ = *s++;
  return dst;
}
extern "C" void *memset(void *dst, int c, __SIZE_TYPE__ n) {
  char *d = static_cast<char *>(dst);
  while (n--)
    *d++ = static_cast<char>(c);
  return dst;
}
// AEABI spellings the compiler emits for memcpy/memmove/
// memset, including the 4/8-byte-aligned variants it picks
// when the destination alignment is known (e.g. the emutls
// stub zeroing its 128-byte slot lowers to __aeabi_memclr4).
// In a sysroot link compiler-rt builtins provides them.
extern "C" void __aeabi_memcpy(void *dst, const void *src, __SIZE_TYPE__ n) {
  memcpy(dst, src, n);
}
extern "C" void __aeabi_memcpy4(void *dst, const void *src, __SIZE_TYPE__ n) {
  memcpy(dst, src, n);
}
extern "C" void __aeabi_memcpy8(void *dst, const void *src, __SIZE_TYPE__ n) {
  memcpy(dst, src, n);
}
extern "C" void __aeabi_memmove(void *dst, const void *src, __SIZE_TYPE__ n) {
  char *d = static_cast<char *>(dst);
  const char *s = static_cast<const char *>(src);
  if (d < s) {
    while (n--)
      *d++ = *s++;
  } else {
    d += n;
    s += n;
    while (n--)
      *--d = *--s;
  }
}
extern "C" void __aeabi_memmove4(void *dst, const void *src, __SIZE_TYPE__ n) {
  __aeabi_memmove(dst, src, n);
}
extern "C" void __aeabi_memmove8(void *dst, const void *src, __SIZE_TYPE__ n) {
  __aeabi_memmove(dst, src, n);
}
extern "C" void __aeabi_memset(void *dst, __SIZE_TYPE__ n, int c) {
  memset(dst, c, n);
}
extern "C" void __aeabi_memset4(void *dst, __SIZE_TYPE__ n, int c) {
  memset(dst, c, n);
}
extern "C" void __aeabi_memset8(void *dst, __SIZE_TYPE__ n, int c) {
  memset(dst, c, n);
}
extern "C" void __aeabi_memclr(void *dst, __SIZE_TYPE__ n) {
  memset(dst, 0, n);
}
extern "C" void __aeabi_memclr4(void *dst, __SIZE_TYPE__ n) {
  memset(dst, 0, n);
}
extern "C" void __aeabi_memclr8(void *dst, __SIZE_TYPE__ n) {
  memset(dst, 0, n);
}
extern "C" void *calloc(__SIZE_TYPE__ n, __SIZE_TYPE__ size) {
  void *p = malloc(n * size);
  if (p)
    memset(p, 0, n * size);
  return p;
}

// libunwind entry points (real ones from libunwind.a).
extern "C" int _Unwind_RaiseException(void *) { return 5; }
extern "C" void _Unwind_Resume(void *) {}
extern "C" int __gnu_unwind_frame(void *, void *) { return 0; }
extern "C" unsigned _Unwind_GetLanguageSpecificData(void *) { return 0; }
extern "C" unsigned _Unwind_GetRegionStart(void *) { return 0; }
extern "C" int _Unwind_VRS_Get(void *, int, unsigned, int, void *) {
  return 0;
}
extern "C" int _Unwind_VRS_Set(void *, int, unsigned, int, void *) {
  return 0;
}
extern "C" int __aeabi_unwind_cpp_pr0(int, void *, void *) { return 8; }
extern "C" int __aeabi_unwind_cpp_pr1(int, void *, void *) { return 8; }
extern "C" int __aeabi_unwind_cpp_pr2(int, void *, void *) { return 8; }

// Emulated TLS, one storage block per control variable.
// Control layout {size, align, index, template} matches
// compiler-rt emutls; the real __emutls_get_address comes
// from builtins in a sysroot link.
struct EmutlsControl {
  __SIZE_TYPE__ size;
  __SIZE_TYPE__ align;
  __SIZE_TYPE__ index;
  void *templ;
};
struct EmutlsSlot {
  EmutlsControl *control;
  char storage[128];
  bool used;
};
static EmutlsSlot emutls_slots[8];
extern "C" void *__emutls_get_address(EmutlsControl *control) {
  for (auto &slot : emutls_slots) {
    if (slot.used && slot.control == control)
      return slot.storage;
  }
  for (auto &slot : emutls_slots) {
    if (!slot.used) {
      slot.used = true;
      slot.control = control;
      memset(slot.storage, 0, sizeof(slot.storage));
      if (control->templ)
        memcpy(slot.storage, control->templ, control->size);
      return slot.storage;
    }
  }
  return nullptr;
}

// The MSVC guard protocol's inline check loads the guard
// with an unordered atomic load, which ARMv5TE (no LDREX)
// lowers to __atomic_load_4.  The real one is the lock-based
// compiler-rt builtins implementation in a sysroot link;
// this plain load closes the -nostdlib link (the fakes below
// are single-threaded anyway).
extern "C" unsigned __atomic_load_4(const volatile void *ptr, int) {
  return *static_cast<const volatile unsigned *>(ptr);
}

// coredll synchronization imports (single-threaded fakes).
// The runtime declares these __declspec(dllimport), so the
// link needs the __imp_ pointers, not the functions.
typedef unsigned int DWORD;
typedef int BOOL;
static void fake_InitializeCriticalSection(void *) {}
static void fake_EnterCriticalSection(void *) {}
static void fake_LeaveCriticalSection(void *) {}
static void *fake_CreateEventW(void *, BOOL, BOOL, const unsigned short *) {
  static int event;
  return &event;
}
static BOOL fake_EventModify(void *, DWORD) { return 1; }
static DWORD fake_WaitForSingleObject(void *, DWORD) { return 0; }
static void fake_Sleep(DWORD) {}
static int fake_InterlockedCompareExchange(volatile int *target,
                                           int exchange, int comparand) {
  int old = *target;
  if (old == comparand)
    *target = exchange;
  return old;
}
static int fake_InterlockedExchange(volatile int *target, int value) {
  int old = *target;
  *target = value;
  return old;
}
extern "C" {
void *__imp_InitializeCriticalSection =
    reinterpret_cast<void *>(&fake_InitializeCriticalSection);
void *__imp_EnterCriticalSection =
    reinterpret_cast<void *>(&fake_EnterCriticalSection);
void *__imp_LeaveCriticalSection =
    reinterpret_cast<void *>(&fake_LeaveCriticalSection);
void *__imp_CreateEventW = reinterpret_cast<void *>(&fake_CreateEventW);
void *__imp_EventModify = reinterpret_cast<void *>(&fake_EventModify);
void *__imp_WaitForSingleObject =
    reinterpret_cast<void *>(&fake_WaitForSingleObject);
void *__imp_Sleep = reinterpret_cast<void *>(&fake_Sleep);
void *__imp_InterlockedCompareExchange =
    reinterpret_cast<void *>(&fake_InterlockedCompareExchange);
void *__imp_InterlockedExchange =
    reinterpret_cast<void *>(&fake_InterlockedExchange);
}
