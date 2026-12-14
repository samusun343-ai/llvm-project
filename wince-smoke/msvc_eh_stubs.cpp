//===-- msvc_eh_stubs.cpp - nostdlib stubs for the EH smoke -*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// malloc/free/abort/_Unwind_*/emutls stubs closing the
// -nostdlib links of build-msvc-eh.sh (the exception smoke exe
// and, for the E2 DLL-crossing check, both the DLL and its
// exe).  Each image gets its own copy, so heap and emutls state
// are per-image exactly as with the statically linked runtime;
// in a real sysroot link these come from libc/libunwind/
// compiler-rt.  The bump heap never frees: free() is a no-op,
// which is also what makes cross-image exception-object
// destruction safe here (the exe frees what the DLL allocated).
//
//===----------------------------------------------------------------------===//

// ---- stubs for the -nostdlib link ---------------------------------------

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
extern "C" void *calloc(__SIZE_TYPE__ n, __SIZE_TYPE__ size);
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

// libunwind entry points the personality/throw runtime
// reference.  Real ones come from libunwind.a in a sysroot
// link; these stubs only close the -nostdlib link.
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
// Compact-model personalities for frames without landing
// pads; libunwind provides the real ones in a sysroot link.
extern "C" int __aeabi_unwind_cpp_pr0(int, void *, void *) { return 8; }
extern "C" int __aeabi_unwind_cpp_pr1(int, void *, void *) { return 8; }
extern "C" int __aeabi_unwind_cpp_pr2(int, void *, void *) { return 8; }

// emulated TLS for the runtime's per-thread state.  The real
// __emutls_get_address comes from compiler-rt builtins; this
// single-context stub matches the control layout
// {size, align, index, template}.
struct EmutlsControl {
  __SIZE_TYPE__ size;
  __SIZE_TYPE__ align;
  __SIZE_TYPE__ index;
  void *templ;
};
static char emutls_storage[256];
extern "C" void *__emutls_get_address(EmutlsControl *control) {
  if (control->templ)
    memcpy(emutls_storage, control->templ, control->size);
  return emutls_storage;
}


// Allocation size for the bad_alloc/new-handler checks in
// msvc_eh.cpp: far beyond the stub heap, and opaque to the
// compiler so the allocation is not constant-folded away.
volatile __SIZE_TYPE__ wince_eh_huge_size =
    static_cast<__SIZE_TYPE__>(1) << 30;

// The MSVC guard protocol's inline check loads the guard
// with an unordered atomic load, which ARMv5TE (no LDREX)
// lowers to __atomic_load_4.  The real one is the lock-based
// compiler-rt builtins implementation in a sysroot link;
// this plain load closes the -nostdlib link (the fakes below
// are single-threaded anyway).
extern "C" unsigned __atomic_load_4(const volatile void *ptr, int) {
  return *static_cast<const volatile unsigned *>(ptr);
}

// coredll synchronization imports for the _Init_thread_*
// runtime (stage E4; the smoke source's function-local
// statics are guarded by it).  Single-threaded fakes; the
// real ones come from the coredll import library.
typedef unsigned int DWORD;
typedef int BOOL;
static void fake_InitializeCriticalSection(void *) {}
static void fake_EnterCriticalSection(void *) {}
static void fake_LeaveCriticalSection(void *) {}
static void *fake_CreateEventW(void *, BOOL, BOOL,
                               const unsigned short *) {
  static int event;
  return &event;
}
static BOOL fake_EventModify(void *, DWORD) { return 1; }
static DWORD fake_WaitForSingleObject(void *, DWORD) { return 0; }
static void fake_Sleep(DWORD) {}
static int fake_InterlockedCompareExchange(volatile int *target,
                                           int exchange,
                                           int comparand) {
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
