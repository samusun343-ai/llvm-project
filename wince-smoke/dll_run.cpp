//===-- dll_run.cpp - self-built DLL self-check (stage D1) --------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// One source, two images (build-dll-run.sh):
//   -DDLL_BUILD  -> wince_dll_test.dll, linked with driver -shared,
//                   entry DllMainCRTStartup (wince-sysroot/crt/
//                   crt0_dll.c).  Name exports via
//                   __declspec(dllexport), one ordinal-only export
//                   (@7 NONAME) via wince_dll.def.
//   (default)    -> dll-run.exe.  LoadLibraryW's the DLL from its
//                   own directory (the DLL sits next to the exe in
//                   the app folder on the SD card; see design/dll.md
//                   for the QEMU harness placement), resolves exports
//                   by name (GetProcAddressA) and by ordinal
//                   (GetProcAddressW with MAKEINTRESOURCE form), and
//                   also calls one export through a delay-load name
//                   import (-Wl,--delayload=wince_dll_test.dll),
//                   which is the name-import delay path
//                   design/delayload.md left unmeasured.
//
// D1 contract under test (design/compiler-gaps.md chapter 4,
// design/dll.md): everything stays inside the DLL image -- global
// constructor, atexit registration, throw/catch, malloc/free and
// new/delete pairs.  No exception crosses the boundary, no pointer
// allocated in one image is freed in the other; the two images each
// carry their own statically linked libc/libc++abi/libunwind.
//
// Checks (fail_mask bits, exe side):
//   0x001 DLL not loaded before LoadLibraryW (delay directory does
//         not eager-load it), then LoadLibraryW by full path works
//   0x002 name export wince_dll_add via GetProcAddressA, even
//         (ARM-mode) address, correct result
//   0x004 ordinal export @7 via GetProcAddressW, correct result,
//         and the same function is NOT resolvable by name (NONAME)
//   0x008 DLL state: global ctor ran, user DllMain saw
//         PROCESS_ATTACH, .exidx present and sorted in the DLL
//   0x010 throw/catch completed inside the DLL (typed + int throw,
//         destructor ran during unwind)
//   0x020 malloc/free and new/delete completed inside the DLL
//   0x040 delay-load name import first call resolves and returns
//         correctly, failure hook never called
//   0x080 FreeLibrary unloads (module gone after dropping the
//         exe's and the delay helper's references) and the DLL's
//         atexit handler ran during PROCESS_DETACH (marker file)
//   0x100 reload: second LoadLibraryW re-runs initialisers
//         (ctor count advances or image is fresh), exports work,
//         second unload runs atexit again
//
// Stage D2 cross-boundary exceptions (design/dll.md; the exe is
// the unwind hub, crt/unwind_hub.h).  A second DLL image
// (wince_dll_test2.dll, same source with -DDLL2_BUILD) is loaded
// for the DLL->DLL cases.  WinceCrossError is defined identically
// in every image; catch matching is by mangled name (COFF
// non-unique RTTI), not typeinfo pointer identity.
//   0x200 DLL throw -> exe catch (typed, DLL Guard dtor ran,
//         hub state 2 = registered + eh delegation, uncaught
//         count back to 0 on both sides)
//   0x400 exe throw -> DLL catch (exe callback throws, DLL export
//         catches it, exe Guard dtor ran)
//   0x800 DLL2 throw -> DLL1 catch and DLL1 throw -> DLL2 catch,
//         DLL2 hub state 2, DLL2 unloads cleanly
//   0x1000 DLL catch + rethrow (throw;) -> exe catch, then
//         std::current_exception/rethrow_exception in the exe
//
// Verdict in \Storage Card\RESULT-DLL.TXT, last line authoritative:
//   DLL DONE pass=<0|1> fail_mask=0x<hex>
// The DLL's atexit handler appends to RESULT-DLL-ATEXIT.TXT; the exe
// reads it back, so detach behaviour is measured, not assumed.
// Marker lines are flushed as stages complete, so a crash/wedge
// still localises: no file = exe crt0/loader, BEGIN only = first
// LoadLibraryW (DLL attach path), and so on.
//
//===----------------------------------------------------------------------===//

#include <cstdint>
#include <cstdio>
#include <exception>
#include <cstdlib>
#include <cstring>
#include <unistd.h> /* fsync: stage lines must survive a wedge */

#include "wince_api.h" /* coredll declarations, plain C types */

/* Thrown across image boundaries in the D2 checks.  Identical
 * definition (hence identical mangled name) in exe, DLL1 and DLL2;
 * that name equality is what catch matching uses. */
struct WinceCrossError {
  int code;
};

#ifdef DLL_BUILD

extern "C" char __ImageBase;
extern "C" int __wince_exidx_state; /* crt0_dll.c */
extern "C" volatile int __wince_unwind_hub_state; /* crt0_dll.c */
extern "C" volatile unsigned __wince_unwind_hub_debug[384]; /* crt0_dll.c */

namespace {

int ctor_count;
int dllmain_attach_count;
int dllmain_detach_count;
int dllmain_thread_count;
void *recorded_hinstance;
int atexit_registered;
int dtor_log_count;

/* Detach progress markers (artifact49 wedged in cross-dll2-unload
 * with an empty atexit file): each step appends + flushes so the
 * last marker present localises the wedge inside FreeLibrary.
 * Raw coredll I/O, not libc fopen: DllMain runs under the loader
 * lock, and a marker that itself wedges in the DLL's libc would
 * be indistinguishable from detach never being called. */
void detach_marker(const char *what) {
  static const WCHAR path[] = {
      '\\', 'S', 't', 'o', 'r', 'a', 'g', 'e', ' ', 'C', 'a', 'r', 'd',
      '\\', 'R', 'E', 'S', 'U', 'L', 'T', '-', 'D', 'L', 'L', '-', 'A',
      'T', 'E', 'X', 'I', 'T', '.', 'T', 'X', 'T', 0};
  HANDLE h = CreateFileW(path, WINCE_GENERIC_WRITE, WINCE_FILE_SHARE_RW,
                         nullptr, WINCE_OPEN_ALWAYS,
                         WINCE_FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == WINCE_INVALID_HANDLE_VALUE)
    return;
  SetFilePointer(h, 0, nullptr, 2 /* FILE_END */);
  /* Manual copy, no snprintf: formatting in DllMain under the
   * loader lock is exactly what this marker must not depend on. */
  char buf[96];
  int n = 0;
  const char *pre = "DLL-DETACH ";
  while (*pre)
    buf[n++] = *pre++;
  while (*what && n < 90)
    buf[n++] = *what++;
  buf[n++] = '\n';
  DWORD written = 0;
  WriteFile(h, buf, (DWORD)n, &written, nullptr);
  FlushFileBuffers(h);
  CloseHandle(h);
}

void dll_atexit_handler() {
  detach_marker("atexit-handler");
  /* Runs during DLL_PROCESS_DETACH, inside the DLL's own libc.
   * Absolute path: this image's cwd is its own business. */
  std::FILE *f = std::fopen("\\Storage Card\\RESULT-DLL-ATEXIT.TXT", "a");
  if (f) {
    std::fprintf(f, "DLL-ATEXIT ctor_count=%d attach=%d detach=%d thread=%d\n",
                 ctor_count, dllmain_attach_count, dllmain_detach_count,
                 dllmain_thread_count);
    std::fclose(f);
  }
}

struct GlobalInit {
  GlobalInit() {
    ++ctor_count;
    if (std::atexit(dll_atexit_handler) == 0)
      atexit_registered = 1;
  }
  ~GlobalInit() { detach_marker("global-dtor"); }
};
GlobalInit global_init;

struct Guard {
  ~Guard() { ++dtor_log_count; }
};
struct DllError {
  int code;
};

int thrower(int x) {
  Guard g;
  if (x < 0)
    throw x; /* int throw */
  throw DllError{x + 100};
}

} // namespace

extern "C" int DllMain(void *instance, unsigned reason, void *reserved) {
  (void)reserved;
  recorded_hinstance = instance;
  switch (reason) {
  case 1: /* DLL_PROCESS_ATTACH */
    ++dllmain_attach_count;
    break;
  case 0: /* DLL_PROCESS_DETACH */
    ++dllmain_detach_count;
    detach_marker("dllmain-detach");
    break;
  default: /* THREAD_ATTACH / THREAD_DETACH */
    ++dllmain_thread_count;
    break;
  }
  return 1; /* TRUE */
}

#define DLL_EXPORT __declspec(dllexport)

extern "C" DLL_EXPORT int wince_dll_add(int a, int b) { return a + b; }

/* Ordinal-only export: no dllexport here, wince_dll.def assigns
 * @7 NONAME.  `used` keeps it from being discarded before the
 * linker sees the .def export root. */
extern "C" __attribute__((used)) int wince_dll_ordinal_fn(int a) {
  return a * 7 + 1;
}

extern "C" DLL_EXPORT int wince_dll_delay_add(int a, int b) {
  return a * 1000 + b;
}

/* State bits for the exe's 0x008 check. */
extern "C" DLL_EXPORT unsigned wince_dll_state() {
  unsigned s = 0;
  if (ctor_count > 0)
    s |= 1u; /* global constructor ran */
  if (dllmain_attach_count > 0)
    s |= 2u; /* user DllMain saw PROCESS_ATTACH */
  if (atexit_registered)
    s |= 4u;
  if (__wince_exidx_state == 1)
    s |= 8u; /* .exidx present and sorted in this image */
  if (recorded_hinstance != nullptr)
    s |= 16u;
  return s;
}

extern "C" DLL_EXPORT int wince_dll_ctor_count() { return ctor_count; }
extern "C" DLL_EXPORT unsigned wince_dll_image_base() {
  return (unsigned)(std::uintptr_t)&__ImageBase;
}
extern "C" DLL_EXPORT unsigned wince_dll_hinstance() {
  return (unsigned)(std::uintptr_t)recorded_hinstance;
}

/* Throw and catch entirely inside the DLL.  Positive: typed throw,
 * returns code; negative: int throw, returns value.  Either way the
 * Guard destructor must run during unwind; encoded in the result
 * by returning -999999 if it did not. */
extern "C" DLL_EXPORT int wince_dll_throw_catch(int x) {
  int before = dtor_log_count;
  int result;
  try {
    result = thrower(x);
  } catch (const DllError &e) {
    result = e.code;
  } catch (int v) {
    result = v;
  } catch (...) {
    result = -888888;
  }
  if (dtor_log_count != before + 1)
    return -999999;
  return result;
}

/* malloc/free and new/delete pairs inside the DLL; only the
 * checksum crosses the boundary. */
extern "C" DLL_EXPORT int wince_dll_alloc_checksum(int n) {
  if (n <= 0 || n > 65536)
    return -1;
  unsigned char *p = (unsigned char *)std::malloc((std::size_t)n);
  if (!p)
    return -2;
  for (int i = 0; i < n; ++i)
    p[i] = (unsigned char)(i * 31 + 7);
  long sum = 0;
  for (int i = 0; i < n; ++i)
    sum += p[i];
  std::free(p);

  int *q = new int[96];
  for (int i = 0; i < 96; ++i)
    q[i] = i * i;
  long sum2 = 0;
  for (int i = 0; i < 96; ++i)
    sum2 += q[i];
  delete[] q;
  return (int)(sum + sum2);
}

/* --- Stage D2 cross-boundary exports --- */

extern "C" DLL_EXPORT int wince_dll_hub_state() {
  return __wince_unwind_hub_state;
}

extern "C" DLL_EXPORT unsigned wince_dll_hub_debug(int index) {
  return index >= 0 && index < 384 ? __wince_unwind_hub_debug[index] : 0;
}

extern "C" int __wince_unwind_lookup(std::uintptr_t, std::uintptr_t *,
                                     std::uintptr_t *);
/* Probe the foreign-PC lookup path directly (artifact48 wedged in
 * cross-dll-to-exe with the result file lost): exe passes one of
 * its own function addresses, we report whether this image's
 * unwinder can find its .exidx range, and where. */
extern "C" DLL_EXPORT int wince_dll_lookup_probe(unsigned pc) {
  std::uintptr_t start = 0, end = 0;
  int rc = __wince_unwind_lookup(pc, &start, &end);
  __wince_unwind_hub_debug[90] = (unsigned)start;
  __wince_unwind_hub_debug[91] = (unsigned)end;
  return rc;
}

extern "C" DLL_EXPORT int wince_dll_dtor_count() { return dtor_log_count; }

extern "C" DLL_EXPORT int wince_dll_uncaught() {
  return std::uncaught_exceptions();
}

/* Throw out of the DLL: no catch in this image.  The Guard
 * destructor must run during the cross-boundary unwind. */
extern "C" DLL_EXPORT int wince_dll_throw_cross(int x) {
  Guard g;
  throw WinceCrossError{x};
}

/* Call a foreign function (exe callback or sibling DLL export)
 * and catch its WinceCrossError here.  +2000 marks "caught in
 * this DLL" so the exe can tell where the catch happened. */
extern "C" DLL_EXPORT int wince_dll_call_thrower(int (*fn)(int), int x) {
  try {
    return fn(x);
  } catch (const WinceCrossError &e) {
    return e.code + 2000;
  } catch (...) {
    return -777777;
  }
}

/* Catch in this DLL and rethrow with throw; -- exercises the
 * shared __cxa_eh_globals caught stack across the boundary. */
extern "C" DLL_EXPORT int wince_dll_catch_rethrow(int (*fn)(int), int x) {
  try {
    return fn(x);
  } catch (const WinceCrossError &) {
    throw;
  }
}

#else /* exe side */

extern "C" const void *__wince_unwind_hub_v1(); /* crt0.c, exe hub */

static const char result_path[] = "\\Storage Card\\RESULT-DLL.TXT";
static const char atexit_path[] = "\\Storage Card\\RESULT-DLL-ATEXIT.TXT";
static std::FILE *out;
static unsigned fail_mask;
static int hook_calls;

extern "C" void __wince_delay_load_failure(const char *dll_name,
                                           const char *func_name,
                                           unsigned ordinal,
                                           unsigned long error) {
  ++hook_calls;
  if (out) {
    std::fprintf(out, "DLL hook dll=%s func=%s ordinal=%u error=%lu\n",
                 dll_name ? dll_name : "(null)",
                 func_name ? func_name : "(ordinal)", ordinal, error);
    std::fflush(out);
  }
}

/* Delay-load name import from the self-built DLL.  Declared
 * dllimport so the call goes through the delay IAT slot the helper
 * patches on first use. */
extern "C" __declspec(dllimport) int wince_dll_delay_add(int a, int b);

typedef int (*add_fn)(int, int);
typedef int (*one_fn)(int);
typedef unsigned (*state_fn)();
typedef int (*zero_fn)();
typedef int (*call_thrower_fn)(int (*)(int), int);

/* exe-side thrower for the 0x400 check: the DLL export calls this
 * back and must catch WinceCrossError in the DLL image. */
static int exe_dtor_count;
struct ExeGuard {
  ~ExeGuard() { ++exe_dtor_count; }
};
static int exe_thrower(int x) {
  ExeGuard g;
  throw WinceCrossError{x};
}

static void sync_out() {
  std::fflush(out);
  fsync(fileno(out));
}

static void stage(const char *name) {
  std::fprintf(out, "DLL stage %s\n", name);
  sync_out();
}

static int count_atexit_lines() {
  std::FILE *f = std::fopen(atexit_path, "r");
  if (!f)
    return -1;
  int lines = 0;
  char buf[256];
  while (std::fgets(buf, sizeof(buf), f))
    if (std::strstr(buf, "DLL-ATEXIT"))
      ++lines;
  std::fclose(f);
  return lines;
}

/* Drop references until the module is gone (the exe's LoadLibraryW
 * plus the delay helper's).  Returns how many FreeLibrary calls it
 * took, or -1 if still loaded after the cap. */
static int unload_fully(HMODULE mod, const WCHAR *bare_name) {
  for (int i = 1; i <= 4; ++i) {
    std::fprintf(out, "DLL info unload attempt %d mod=%p\n", i, (void *)mod);
    sync_out();
    BOOL freed = FreeLibrary(mod);
    HMODULE still = GetModuleHandleW(bare_name);
    std::fprintf(out, "DLL info unload attempt %d freed=%d still=%p err=%lu\n",
                 i, (int)freed, (void *)still, (unsigned long)GetLastError());
    sync_out();
    if (still == nullptr)
      return i;
  }
  return -1;
}

int main() {
  out = std::fopen(result_path, "w");
  if (!out)
    return 1;
  std::fprintf(out, "DLL BEGIN\n");
  std::fflush(out);

  /* DLL sits next to the exe in the app folder.  Derive the full
   * path from our own module path; bare-name LoadLibraryW search
   * behaviour on CE is recorded as info, not relied on. */
  static WCHAR exe_path[512];
  static WCHAR dll_path[512];
  static const WCHAR bare_name[] = {'w', 'i', 'n', 'c', 'e', '_', 'd', 'l',
                                    'l', '_', 't', 'e', 's', 't', '.', 'd',
                                    'l', 'l', 0};
  DWORD got = GetModuleFileNameW(nullptr, exe_path, 512);
  std::fprintf(out, "DLL info exe_path_units=%lu\n", (unsigned long)got);
  /* Ground truth for hub discovery (artifact46: DLL-side walk found
   * no exe image): where does this exe actually sit, and what does
   * VirtualQuery say about its allocation? */
  {
    const void *hub_fn_addr = (const void *)&__wince_unwind_hub_v1;
    WINCE_MEMORY_BASIC_INFORMATION info;
    std::size_t rc = VirtualQuery(hub_fn_addr, &info, sizeof(info));
    std::fprintf(out,
                 "DLL info exe_hub_fn=%p exe_thrower=%p mod_null=%p "
                 "vq_rc=%u base=%p alloc=%p alloc_prot=0x%lx "
                 "region=0x%lx state=0x%lx protect=0x%lx type=0x%lx\n",
                 hub_fn_addr, (const void *)&exe_thrower,
                 (void *)GetModuleHandleW(nullptr), (unsigned)rc,
                 info.base_address, info.allocation_base,
                 (unsigned long)info.allocation_protect,
                 (unsigned long)info.region_size,
                 (unsigned long)info.state, (unsigned long)info.protect,
                 (unsigned long)info.type);
    const unsigned *words = (const unsigned *)hub_fn_addr;
    std::fprintf(out, "DLL info exe_hub_words %08x %08x %08x %08x\n",
                 words[0], words[1], words[2], words[3]);
    std::fflush(out);
  }
  int dll_path_ok = 0;
  if (got > 0 && got < 512) {
    int last_sep = -1;
    for (int i = 0; exe_path[i]; ++i)
      if (exe_path[i] == '\\' || exe_path[i] == '/')
        last_sep = i;
    if (last_sep >= 0) {
      int j = 0;
      for (int i = 0; i <= last_sep; ++i)
        dll_path[j++] = exe_path[i];
      for (int i = 0; bare_name[i]; ++i)
        dll_path[j++] = bare_name[i];
      dll_path[j] = 0;
      dll_path_ok = 1;
    }
  }

  int atexit_before = count_atexit_lines();
  std::fprintf(out, "DLL info atexit_lines_before=%d\n", atexit_before);
  std::fflush(out);

  /* 0x001: not eager-loaded by the delay directory, full-path load. */
  stage("before-load");
  HMODULE pre = GetModuleHandleW(bare_name);
  std::fprintf(out, "DLL info preloaded=%p\n", (void *)pre);
  std::fflush(out);
  HMODULE mod = dll_path_ok ? LoadLibraryW(dll_path) : nullptr;
  DWORD load_err = GetLastError();
  std::fprintf(out, "DLL info load mod=%p err=%lu\n", (void *)mod,
               (unsigned long)load_err);
  std::fflush(out);
  if (pre != nullptr || mod == nullptr)
    fail_mask |= 0x001;
  if (mod == nullptr) {
    std::fprintf(out, "DLL DONE pass=0 fail_mask=0x%x\n", fail_mask);
    std::fclose(out);
    return 0;
  }

  /* 0x002: name export.  Resolve and call are separate flushed
   * stages: dll-run18 stopped after "name-export" with no add=
   * line, which localised the hang to GetProcAddressA itself
   * (unaligned export tables, see check_dll_pe.py), not the call
   * into the DLL.  Keep that distinction explicit. */
  stage("name-export-resolve");
  add_fn add = (add_fn)GetProcAddressA(mod, "wince_dll_add");
  std::fprintf(out, "DLL info add=%p err=%lu\n",
               (void *)(std::uintptr_t)add, (unsigned long)GetLastError());
  std::fflush(out);
  stage("name-export-call");
  int add_rc = (add && !((std::uintptr_t)add & 1u)) ? add(19, 23) : 0;
  std::fprintf(out, "DLL info add_rc=%d\n", add_rc);
  std::fflush(out);
  if (!add || ((std::uintptr_t)add & 1u) || add_rc != 42)
    fail_mask |= 0x002;

  /* 0x004: ordinal export @7, NONAME. */
  stage("ordinal-export-resolve");
  one_fn ord = (one_fn)GetProcAddressW(mod, (const WCHAR *)(std::uintptr_t)7);
  void *by_name = GetProcAddressA(mod, "wince_dll_ordinal_fn");
  std::fprintf(out, "DLL info ordinal7=%p by_name=%p\n",
               (void *)(std::uintptr_t)ord, by_name);
  std::fflush(out);
  stage("ordinal-export-call");
  int ord_rc = (ord && !((std::uintptr_t)ord & 1u)) ? ord(6) : 0;
  std::fprintf(out, "DLL info ordinal7_rc=%d\n", ord_rc);
  std::fflush(out);
  if (!ord || ((std::uintptr_t)ord & 1u) || ord_rc != 43 || by_name != nullptr)
    fail_mask |= 0x004;

  /* 0x008: DLL runtime state. */
  stage("state");
  state_fn state = (state_fn)GetProcAddressA(mod, "wince_dll_state");
  zero_fn ctor_count_fn = (zero_fn)GetProcAddressA(mod, "wince_dll_ctor_count");
  state_fn image_base_fn =
      (state_fn)GetProcAddressA(mod, "wince_dll_image_base");
  state_fn hinstance_fn =
      (state_fn)GetProcAddressA(mod, "wince_dll_hinstance");
  unsigned st = state ? state() : 0;
  int ctor1 = ctor_count_fn ? ctor_count_fn() : -1;
  std::fprintf(out,
               "DLL info state=0x%x ctor_count=%d image_base=0x%x "
               "hinstance=0x%x mod=%p\n",
               st, ctor1, image_base_fn ? image_base_fn() : 0,
               hinstance_fn ? hinstance_fn() : 0, (void *)mod);
  std::fflush(out);
  if ((st & 0xfu) != 0xfu || ctor1 < 1)
    fail_mask |= 0x008;

  /* 0x010: exception completed inside the DLL. */
  stage("throw-catch");
  one_fn tc = (one_fn)GetProcAddressA(mod, "wince_dll_throw_catch");
  int tc_pos = tc ? tc(5) : -1;   /* DllError{105} */
  int tc_neg = tc ? tc(-9) : -1;  /* int throw -9 */
  std::fprintf(out, "DLL info throw_catch pos=%d neg=%d\n", tc_pos, tc_neg);
  std::fflush(out);
  if (tc_pos != 105 || tc_neg != -9)
    fail_mask |= 0x010;

  /* 0x020: allocation completed inside the DLL. */
  stage("alloc");
  one_fn alloc = (one_fn)GetProcAddressA(mod, "wince_dll_alloc_checksum");
  int expected = 0;
  for (int i = 0; i < 1000; ++i)
    expected += (unsigned char)(i * 31 + 7);
  for (int i = 0; i < 96; ++i)
    expected += i * i;
  int got_sum = alloc ? alloc(1000) : -1;
  std::fprintf(out, "DLL info alloc_checksum=%d expected=%d\n", got_sum,
               expected);
  std::fflush(out);
  if (got_sum != expected)
    fail_mask |= 0x020;

  /* --- Stage D2 cross-boundary exceptions (0x200..0x1000) --- */
  zero_fn hub_state_fn =
      (zero_fn)GetProcAddressA(mod, "wince_dll_hub_state");
  zero_fn dtor_count_fn =
      (zero_fn)GetProcAddressA(mod, "wince_dll_dtor_count");
  zero_fn dll_uncaught_fn =
      (zero_fn)GetProcAddressA(mod, "wince_dll_uncaught");
  one_fn throw_cross =
      (one_fn)GetProcAddressA(mod, "wince_dll_throw_cross");
  call_thrower_fn call_thrower =
      (call_thrower_fn)GetProcAddressA(mod, "wince_dll_call_thrower");
  call_thrower_fn catch_rethrow =
      (call_thrower_fn)GetProcAddressA(mod, "wince_dll_catch_rethrow");
  int hub_state = hub_state_fn ? hub_state_fn() : -1;
  std::fprintf(out, "DLL info hub_state=%d throw_cross=%p\n", hub_state,
               (void *)(std::uintptr_t)throw_cross);
  one_fn hub_debug_fn = (one_fn)GetProcAddressA(mod, "wince_dll_hub_debug");
  if (hub_debug_fn) {
    std::fprintf(out, "DLL info hub_debug");
    for (int i = 0; i < 384; ++i)
      std::fprintf(out, " [%d]=0x%x", i, (unsigned)hub_debug_fn(i));
    std::fprintf(out, "\n");
  }
  std::fflush(out);

  {
    one_fn lookup_probe =
        (one_fn)GetProcAddressA(mod, "wince_dll_lookup_probe");
    int probe_rc =
        lookup_probe ? lookup_probe((int)(std::uintptr_t)&exe_thrower) : -1;
    std::fprintf(out,
                 "DLL info lookup_probe exe_thrower=%p rc=%d "
                 "exidx=%08x..%08x hits=%u misses=%u last_pc=%08x\n",
                 (const void *)&exe_thrower, probe_rc,
                 hub_debug_fn ? (unsigned)hub_debug_fn(90) : 0,
                 hub_debug_fn ? (unsigned)hub_debug_fn(91) : 0,
                 hub_debug_fn ? (unsigned)hub_debug_fn(87) : 0,
                 hub_debug_fn ? (unsigned)hub_debug_fn(88) : 0,
                 hub_debug_fn ? (unsigned)hub_debug_fn(89) : 0);
    sync_out();
  }

  /* 0x200: DLL throw -> exe catch. */
  stage("cross-dll-to-exe");
  {
    int dtor_before = dtor_count_fn ? dtor_count_fn() : -1;
    int caught = -1;
    try {
      if (throw_cross)
        throw_cross(31);
    } catch (const WinceCrossError &e) {
      caught = e.code;
    } catch (...) {
      caught = -2;
    }
    int dtor_after = dtor_count_fn ? dtor_count_fn() : -1;
    int dll_uncaught = dll_uncaught_fn ? dll_uncaught_fn() : -1;
    std::fprintf(out,
                 "DLL info cross dll->exe caught=%d dtor %d->%d "
                 "uncaught exe=%d dll=%d\n",
                 caught, dtor_before, dtor_after,
                 std::uncaught_exceptions(), dll_uncaught);
    std::fflush(out);
    if (hub_state != 2 || caught != 31 || dtor_after != dtor_before + 1 ||
        std::uncaught_exceptions() != 0 || dll_uncaught != 0)
      fail_mask |= 0x200;
    if (hub_debug_fn) {
      std::fprintf(out, "DLL info hub_debug_after_cross");
      for (int i = 0; i < 96; ++i)
        std::fprintf(out, " [%d]=0x%x", i, (unsigned)hub_debug_fn(i));
      std::fprintf(out, "\n");
      std::fflush(out);
    }
  }

  /* 0x400: exe throw -> DLL catch (callback into the exe). */
  stage("cross-exe-to-dll");
  {
    int dtor_before = exe_dtor_count;
    int rc = call_thrower ? call_thrower(exe_thrower, 41) : -1;
    std::fprintf(out, "DLL info cross exe->dll rc=%d dtor %d->%d\n", rc,
                 dtor_before, exe_dtor_count);
    std::fflush(out);
    if (rc != 2041 || exe_dtor_count != dtor_before + 1 ||
        std::uncaught_exceptions() != 0)
      fail_mask |= 0x400;
  }

  /* 0x800: DLL -> DLL, both directions, via a second DLL image
   * sitting next to the exe like the first. */
  stage("cross-dll-to-dll-load");
  static WCHAR dll2_path[512];
  static const WCHAR bare_name2[] = {'w', 'i', 'n', 'c', 'e', '_', 'd', 'l',
                                     'l', '_', 't', 'e', 's', 't', '2', '.',
                                     'd', 'l', 'l', 0};
  int dll2_path_ok = 0;
  if (dll_path_ok) {
    int last_sep = -1;
    for (int i = 0; exe_path[i]; ++i)
      if (exe_path[i] == '\\' || exe_path[i] == '/')
        last_sep = i;
    int j = 0;
    for (int i = 0; i <= last_sep; ++i)
      dll2_path[j++] = exe_path[i];
    for (int i = 0; bare_name2[i]; ++i)
      dll2_path[j++] = bare_name2[i];
    dll2_path[j] = 0;
    dll2_path_ok = last_sep >= 0;
  }
  HMODULE mod_dll2 = dll2_path_ok ? LoadLibraryW(dll2_path) : nullptr;
  std::fprintf(out, "DLL info dll2 load mod=%p err=%lu\n",
               (void *)mod_dll2, (unsigned long)GetLastError());
  std::fflush(out);
  if (mod_dll2 == nullptr) {
    fail_mask |= 0x800;
    fail_mask |= 0x1000;
  } else {
    zero_fn hub_state2_fn =
        (zero_fn)GetProcAddressA(mod_dll2, "wince_dll_hub_state");
    one_fn throw_cross2 =
        (one_fn)GetProcAddressA(mod_dll2, "wince_dll_throw_cross");
    call_thrower_fn call_thrower2 =
        (call_thrower_fn)GetProcAddressA(mod_dll2, "wince_dll_call_thrower");
    int hub_state2 = hub_state2_fn ? hub_state2_fn() : -1;
    stage("cross-dll2-to-dll1");
    int rc_a = (call_thrower && throw_cross2)
                   ? call_thrower(throw_cross2, 52)
                   : -1;
    stage("cross-dll1-to-dll2");
    int rc_b = (call_thrower2 && throw_cross)
                   ? call_thrower2(throw_cross, 53)
                   : -1;
    std::fprintf(out,
                 "DLL info cross dll2->dll1 rc=%d dll1->dll2 rc=%d "
                 "hub_state2=%d uncaught=%d\n",
                 rc_a, rc_b, hub_state2, std::uncaught_exceptions());
    std::fflush(out);
    if (hub_state2 != 2 || rc_a != 2052 || rc_b != 2053 ||
        std::uncaught_exceptions() != 0)
      fail_mask |= 0x800;

    /* 0x1000: DLL1 catches DLL2's throw and rethrows (throw;);
     * the exe catches it, then current_exception/rethrow. */
    stage("cross-rethrow");
    int caught = -1;
    std::exception_ptr saved;
    try {
      if (catch_rethrow && throw_cross2)
        catch_rethrow(throw_cross2, 64);
    } catch (const WinceCrossError &e) {
      caught = e.code;
      saved = std::current_exception();
    } catch (...) {
      caught = -2;
    }
    int recaught = -1;
    try {
      if (saved)
        std::rethrow_exception(saved);
    } catch (const WinceCrossError &e) {
      recaught = e.code;
    } catch (...) {
      recaught = -2;
    }
    std::fprintf(out, "DLL info cross rethrow caught=%d recaught=%d\n",
                 caught, recaught);
    std::fflush(out);
    if (caught != 64 || recaught != 64 ||
        std::uncaught_exceptions() != 0)
      fail_mask |= 0x1000;

    stage("cross-dll2-unload");
    int frees_dll2 = unload_fully(mod_dll2, bare_name2);
    std::fprintf(out, "DLL info dll2 frees=%d\n", frees_dll2);
    std::fflush(out);
    if (frees_dll2 < 1)
      fail_mask |= 0x800;
  }

  /* 0x040: delay-load name import, first call.  The module is
   * already loaded by full path; the helper LoadLibraryW's it by
   * bare name, which must return the same module (and bumps the
   * reference count -- unload_fully accounts for it). */
  stage("delay-call");
  int delay_rc = wince_dll_delay_add(4, 2);
  std::fprintf(out, "DLL info delay_add=%d hook_calls=%d\n", delay_rc,
               hook_calls);
  std::fflush(out);
  if (delay_rc != 4002 || hook_calls != 0)
    fail_mask |= 0x040;

  /* 0x080: unload runs PROCESS_DETACH + atexit. */
  stage("unload");
  int frees = unload_fully(mod, bare_name);
  int atexit_after = count_atexit_lines();
  std::fprintf(out, "DLL info frees=%d atexit_lines=%d (before %d)\n", frees,
               atexit_after, atexit_before);
  std::fflush(out);
  if (frees < 1 || atexit_after <= atexit_before)
    fail_mask |= 0x080;

  /* 0x100: reload re-runs initialisers and exports work again.
   * ctor_count either restarts (fresh image) or advances (image
   * kept mapped, crt state machine re-ran); both are acceptable,
   * a stuck count with the old value and no new atexit line is
   * not.  The delay IAT slot still points into the first mapping,
   * so the delay function is deliberately not called again. */
  stage("reload");
  HMODULE mod2 = dll_path_ok ? LoadLibraryW(dll_path) : nullptr;
  std::fprintf(out, "DLL info reload mod=%p err=%lu\n", (void *)mod2,
               (unsigned long)GetLastError());
  std::fflush(out);
  if (mod2 == nullptr) {
    fail_mask |= 0x100;
  } else {
    add_fn add2 = (add_fn)GetProcAddressA(mod2, "wince_dll_add");
    zero_fn ctor2_fn = (zero_fn)GetProcAddressA(mod2, "wince_dll_ctor_count");
    state_fn state2_fn = (state_fn)GetProcAddressA(mod2, "wince_dll_state");
    int ctor2 = ctor2_fn ? ctor2_fn() : -1;
    unsigned st2 = state2_fn ? state2_fn() : 0;
    std::fprintf(out, "DLL info reload ctor_count=%d state=0x%x add=%d\n",
                 ctor2, st2, add2 ? add2(1, 2) : -1);
    std::fflush(out);
    if (!add2 || add2(1, 2) != 3 || ctor2 < 1 || (st2 & 0xfu) != 0xfu)
      fail_mask |= 0x100;
    int frees2 = unload_fully(mod2, bare_name);
    int atexit_final = count_atexit_lines();
    std::fprintf(out, "DLL info reload frees=%d atexit_lines=%d\n", frees2,
                 atexit_final);
    std::fflush(out);
    if (frees2 < 1 || atexit_final <= atexit_after)
      fail_mask |= 0x100;
  }

  std::fprintf(out, "DLL DONE pass=%d fail_mask=0x%x\n",
               fail_mask == 0 ? 1 : 0, fail_mask);
  std::fclose(out);
  return 0;
}

#endif
