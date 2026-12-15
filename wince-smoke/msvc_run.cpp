//===-- msvc_run.cpp - MSVC-compatibility self-check -------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// MSVC-style source compiled with the WinCE defaults
// (-fdeclspec -fms-extensions, NOT -fms-compatibility; see
// design/msvc.md).  What is exercised:
//   * predefined macros: _WIN32/UNDER_CE/_WIN32_WCE/_M_ARM, and
//     the policy that _MSC_VER is NOT defined by default
//   * type widths: long 4, wchar_t 2, __int64 8, signed char
//   * __declspec(dllexport/selectany/thread/align/noreturn)
//   * __stdcall/__cdecl/__fastcall/__thiscall/WINAPI (accepted,
//     ignored on ARM), __forceinline/__assume/__noop/__alignof
//   * #pragma pack, #pragma comment(lib, ...), __pragma
//   * MSVC CRT names: _stricmp family, _itoa/_i64toa/_atoi64,
//     _splitpath/_makepath/_fullpath, _open/_tell/_filelength/
//     _eof, _mkdir/_getcwd/_getpid, _snprintf truncation
//     semantics, _fileno
//   * SAL annotations (sal.h), intrin.h interlocked/barrier/nop
//   * calling an MSVC-mangled symbol name from Itanium-ABI code
//     via an asm label (the coredll C++ export route; here the
//     definition is local so the sample is self-contained)
//   * C++ try/catch + RAII cleanup as the supported replacement
//     for __try/__finally (SEH __try is not supported on WinCE;
//     see design/msvc.md)
//
// Verdict in \Storage Card\RESULT-MSVC.TXT, last line:
//   MSVC DONE pass=<0|1> fail_mask=0x<hex>
//
//===----------------------------------------------------------------------===//

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

#include <direct.h>
#include <intrin.h>
#include <io.h>
#include <math.h>
#include <process.h>
#include <sal.h>
#include <time.h>
#include <windows.h>

#pragma comment(lib, "coredll.lib")
__pragma(comment(lib, "ws2.lib"))

// ---- compile-time surface -------------------------------------------

#if !defined(_WIN32) || !defined(UNDER_CE) || !defined(_WIN32_WCE)
#error "WinCE predefined macros missing"
#endif
#if defined(_MSC_VER)
#error "_MSC_VER must not be defined by default (opt-in only)"
#endif
#ifndef _M_ARM
#error "_M_ARM missing"
#endif

static_assert(sizeof(long) == 4, "long is 4 bytes");
static_assert(sizeof(wchar_t) == 2, "wchar_t is 2 bytes");
static_assert(sizeof(__int64) == 8, "__int64 is 8 bytes");
static_assert(sizeof(__int32) == 4, "__int32 is 4 bytes");
static_assert(sizeof(void *) == 4, "pointer is 4 bytes");
static_assert((char)-1 < 0, "plain char is signed (MSVC default)");

// -fms-extensions is on by default for the MS syntax surface, but
// list-init narrowing must stay ill-formed (standard C++ semantics,
// as on windows-msvc): narrowing-detection SFINAE must see it.
namespace {
struct NarrowTrue { static constexpr bool value = true; };
struct NarrowFalse { static constexpr bool value = false; };
template <typename To, typename From>
constexpr auto is_non_narrowing(From a)
    -> decltype(To{a}, NarrowTrue()) { return {}; }
template <typename To>
constexpr auto is_non_narrowing(...) -> NarrowFalse { return {}; }
} // namespace
static_assert(!decltype(is_non_narrowing<char>(32768))::value,
              "narrowing list-init is ill-formed under -fms-extensions");
static_assert(decltype(is_non_narrowing<int>(42))::value,
              "non-narrowing list-init stays well-formed");

#pragma pack(push, 1)
struct Packed {
  char c;
  int i;
  short s;
};
#pragma pack(pop)
static_assert(sizeof(Packed) == 7, "#pragma pack(1)");

struct __declspec(align(16)) Aligned {
  char c;
};
static_assert(alignof(Aligned) == 16, "__declspec(align)");

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wextern-initializer"
__declspec(selectany) extern int selectany_var = 42;
#pragma clang diagnostic pop
__declspec(thread) int tls_var = 7;
__declspec(dllexport) extern "C" int msvc_exported_add(int a, int b) {
  return a + b;
}
__declspec(noreturn) void msvc_never_called();

__forceinline int force_inlined(int x) { return x * 2; }
__inline int plain_inlined(int x) { return x + 1; }

int __cdecl cdecl_add(int a, int b) { return a + b; }
int __stdcall stdcall_sub(int a, int b) { return a - b; }
int __fastcall fastcall_mul(int a, int b) { return a * b; }
typedef int(WINAPI *winapi_cb)(int, int);
typedef int(CALLBACK *callback_cb)(int, int);

struct Thiscall {
  int base;
  int __thiscall add(int x) { return base + x; }
};

static int assume_positive(int x) {
  __assume(x > 0);
  __noop(x, 1, 2);
  return x;
}

static _Ret_maybenull_ char *sal_dup(_In_z_ const char *s,
                                     _Out_opt_ int *len) {
  if (len)
    *len = (int)std::strlen(s);
  return _strdup(s);
}

// MSVC-mangled name, defined locally: ?add@Sample@@QAAHH@Z is the
// MSVC mangling of "public: int Sample::add(int)" (__thiscall).
// The asm label pins the symbol name; the explicit self pointer
// is the __thiscall argument layout on ARM (this in r0).
struct Sample {
  int base;
};
extern "C" int sample_add_impl(Sample *self, int x)
    __asm__("?add@Sample@@QAAHH@Z");
extern "C" int sample_add_impl(Sample *self, int x) {
  return self->base + x;
}
extern "C" int sample_add_call(Sample *self, int x)
    __asm__("?add@Sample@@QAAHH@Z");

static int cleanup_log;
struct Guard {
  ~Guard() { cleanup_log++; }
};
static int throw_and_cleanup() {
  Guard g;
  throw 5;
}

enum {
  CHK_MACROS_TYPES = 1u << 0,
  CHK_DECLSPEC = 1u << 1,
  CHK_CALLCONV = 1u << 2,
  CHK_INLINE_ASSUME = 1u << 3,
  CHK_PRAGMA = 1u << 4,
  CHK_CRT_STRING = 1u << 5,
  CHK_CRT_STDLIB = 1u << 6,
  CHK_CRT_IO = 1u << 7,
  CHK_SAL_INTRIN = 1u << 8,
  CHK_MANGLED = 1u << 9,
  CHK_EH_CLEANUP = 1u << 10,
  CHK_WINAPI = 1u << 11,
};

static unsigned fail_mask;
static const char result_path[] = "\\Storage Card\\RESULT-MSVC.TXT";

int main() {
  FILE *f = std::fopen(result_path, "w");
  if (f == NULL)
    return 2;
  std::fprintf(f, "MSVC BEGIN\n");
  std::fflush(f);

  // Macros and type widths (mostly static_assert above).
  if (_M_ARM != 5 || _WIN32_WCE != 0x0600)
    fail_mask |= CHK_MACROS_TYPES;
  if (sizeof(Packed) != 7 || __alignof(double) != 8)
    fail_mask |= CHK_PRAGMA;

  // __declspec surface.
  tls_var = 99;
  if (selectany_var != 42 || tls_var != 99 ||
      msvc_exported_add(20, 22) != 42)
    fail_mask |= CHK_DECLSPEC;

  // Calling conventions: all the same convention on ARM.
  winapi_cb cb = &stdcall_sub;
  callback_cb cb2 = &cdecl_add;
  Thiscall tc{100};
  if (cdecl_add(1, 2) != 3 || stdcall_sub(5, 2) != 3 ||
      fastcall_mul(3, 4) != 12 || cb(9, 4) != 5 || cb2(9, 4) != 13 ||
      tc.add(23) != 123)
    fail_mask |= CHK_CALLCONV;

  if (force_inlined(21) != 42 || plain_inlined(41) != 42 ||
      assume_positive(42) != 42 || std::strlen(__FUNCTION__) == 0)
    fail_mask |= CHK_INLINE_ASSUME;

  // MSVC CRT string names.
  char buf[64];
  std::strcpy(buf, "AbC");
  wchar_t *wdup = _wcsdup(L"WinCE");
  if (_stricmp("abc", "ABC") != 0 || _strnicmp("abcd", "ABCE", 3) != 0 ||
      _memicmp("aBc", "AbC", 3) != 0 ||
      std::strcmp(_strlwr(buf), "abc") != 0 ||
      std::strcmp(_strupr(buf), "ABC") != 0 ||
      std::strcmp(_strrev(buf), "CBA") != 0 || wdup == NULL ||
      _wcsicmp(wdup, L"wince") != 0)
    fail_mask |= CHK_CRT_STRING;
  std::free(wdup);

  // MSVC CRT stdlib names.
  char num[64];
  char drive[_MAX_DRIVE], dir[_MAX_DIR], fname[_MAX_FNAME], ext[_MAX_EXT];
  char made[_MAX_PATH];
  char full[_MAX_PATH];
  _splitpath("C:\\Storage Card\\dir\\file.txt", drive, dir, fname, ext);
  _makepath(made, drive, dir, fname, ext);
  if (std::strcmp(_itoa(-123, num, 10), "-123") != 0 ||
      std::strcmp(_itoa(255, num, 16), "ff") != 0 ||
      std::strcmp(_i64toa(-5000000000LL, num, 10), "-5000000000") != 0 ||
      _atoi64("5000000000") != 5000000000LL ||
      _strtoi64("0x2a", NULL, 0) != 42 ||
      _byteswap_ulong(0x01020304UL) != 0x04030201UL ||
      _rotl(0x80000000u, 1) != 1u || _rotr(1u, 1) != 0x80000000u ||
      std::strcmp(drive, "C:") != 0 || std::strcmp(fname, "file") != 0 ||
      std::strcmp(ext, ".txt") != 0 ||
      std::strcmp(made, "C:\\Storage Card\\dir\\file.txt") != 0 ||
      _fullpath(full, "a/../b.txt", sizeof full) == NULL ||
      std::strstr(full, "/b.txt") == NULL ||
      std::strstr(full, "..") != NULL)
    fail_mask |= CHK_CRT_STDLIB;

  // MSVC CRT io/direct/process names + _snprintf semantics.
  {
    char small[4];
    int rc = _snprintf(small, sizeof small, "abcdef");
    /* MSVC: -1 and no NUL; buffer holds "abcd". */
    if (rc != -1 || std::memcmp(small, "abcd", 4) != 0)
      fail_mask |= CHK_CRT_IO;
    if (_snprintf(small, sizeof small, "ab") != 2 ||
        std::strcmp(small, "ab") != 0)
      fail_mask |= CHK_CRT_IO;
  }
  {
    const char *path = "\\Storage Card\\MSVC-IO.TMP";
    int fd = _open(path, _O_CREAT | _O_TRUNC | _O_RDWR | _O_BINARY, 0666);
    if (fd < 0 || _write(fd, "hello", 5) != 5 || _tell(fd) != 5 ||
        _filelength(fd) != 5 || _eof(fd) != 1 || _lseek(fd, 0, SEEK_SET) != 0 ||
        _eof(fd) != 0 || _close(fd) != 0 || _unlink(path) != 0)
      fail_mask |= CHK_CRT_IO;
    char cwd[256];
    if (_getcwd(cwd, sizeof cwd) == NULL || cwd[0] != '/' ||
        _getpid() <= 0 || _fileno(f) < 0)
      fail_mask |= CHK_CRT_IO;
    if (_mkdir("\\Storage Card\\MSVC-DIR") != 0 ||
        _rmdir("\\Storage Card\\MSVC-DIR") != 0)
      fail_mask |= CHK_CRT_IO;
  }

  // SAL + intrin.
  {
    int len = 0;
    char *dup = sal_dup("sal", &len);
    volatile long counter = 41;
    long prev = _InterlockedExchangeAdd(&counter, 1);
    long cas = _InterlockedCompareExchange(&counter, 100, 42);
    _ReadWriteBarrier();
    __nop();
    if (dup == NULL || std::strcmp(dup, "sal") != 0 || len != 3 ||
        prev != 41 || cas != 42 || counter != 100 ||
        _InterlockedIncrement(&counter) != 101)
      fail_mask |= CHK_SAL_INTRIN;
    std::free(dup);
  }

  // MSVC-mangled symbol through an asm label.
  {
    Sample s{40};
    if (sample_add_call(&s, 2) != 42)
      fail_mask |= CHK_MANGLED;
  }

  // C++ EH cleanup (the __try/__finally replacement).
  {
    cleanup_log = 0;
    int caught = 0;
    try {
      throw_and_cleanup();
    } catch (int v) {
      caught = v;
    }
    if (caught != 5 || cleanup_log != 1)
      fail_mask |= CHK_EH_CLEANUP;
  }

  // windows.h WINAPI surface.
  {
    DWORD(WINAPI *tick)(void) = &GetTickCount;
    DWORD before = tick();
    Sleep(1);
    if (GetTickCount() < before)
      fail_mask |= CHK_WINAPI;
    char date[16], tim[16];
    if (std::strlen(_strdate(date)) != 8 || std::strlen(_strtime(tim)) != 8 ||
        _finite(1.0) != 1 || _isnan(1.0) != 0 ||
        _fpclass(1.0) != _FPCLASS_PN || _hypot(3.0, 4.0) != 5.0)
      fail_mask |= CHK_WINAPI;
  }

  std::fprintf(f, "MSVC DONE pass=%d fail_mask=0x%x\n",
               fail_mask == 0 ? 1 : 0, fail_mask);
  std::fclose(f);
  return fail_mask == 0 ? 0 : 1;
}
