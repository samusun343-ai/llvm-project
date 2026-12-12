//===-- WinCE OS API declarations used by the OS layer ----------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Minimal, self-contained declarations of the coredll entry points the
// WinCE OS layer calls directly.  This is NOT a Win32 SDK header: only
// the functions actually used are declared, with plain C types (no
// windows.h).  Existence of each entry point (and its coredll ordinal,
// noted in the trailing comment) was verified against the
// device-generated coredll.def (ordinal numbers only); the import
// library generated from that .def is what binds these names, so no
// ordinal is hard-coded here.  This header is the LLVM libc home of
// what wince-sysroot/crt/wince_api.h declares for crt/libc-min; the
// two converge as the migration proceeds (design/libc-migration.md).
//
// Notably ABSENT on the device: ExitProcess, TlsAlloc/TlsFree,
// GetStdHandle/SetStdHandle, GetCurrentProcessId/GetCurrentThreadId,
// FormatMessageA, FlsAlloc, INIT_ONCE/SRWLOCK entry points,
// _aligned_malloc/_aligned_free, OutputDebugStringA, GetCommandLineA.
// OS-layer code must not assume any of those.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_API_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_API_H

#include "src/__support/macros/config.h"

#include <stddef.h>
#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {

using HANDLE = void *;
using DWORD = uint32_t;
using BOOL = int32_t;
using WCHAR = uint16_t; // UTF-16 code unit; wchar_t is 2 bytes on target

inline const HANDLE INVALID_HANDLE_VALUE =
    reinterpret_cast<HANDLE>(static_cast<intptr_t>(-1));

// VirtualAlloc / VirtualFree flags and page protection.
inline constexpr DWORD MEM_COMMIT = 0x00001000u;
inline constexpr DWORD MEM_RESERVE = 0x00002000u;
inline constexpr DWORD MEM_RELEASE = 0x00008000u;
inline constexpr DWORD PAGE_NOACCESS = 0x01u;
inline constexpr DWORD PAGE_READWRITE = 0x04u;

// CreateFileW access / share / disposition.  Note: there is no
// FILE_SHARE_DELETE on CE; passing the desktop bit makes every open
// fail on device (measured).  Share mode is READ|WRITE only.
inline constexpr DWORD GENERIC_READ = 0x80000000u;
inline constexpr DWORD GENERIC_WRITE = 0x40000000u;
inline constexpr DWORD FILE_SHARE_READ = 0x00000001u;
inline constexpr DWORD FILE_SHARE_WRITE = 0x00000002u;
inline constexpr DWORD FILE_SHARE_RW = FILE_SHARE_READ | FILE_SHARE_WRITE;
inline constexpr DWORD CREATE_NEW = 1u;
inline constexpr DWORD CREATE_ALWAYS = 2u;
inline constexpr DWORD OPEN_EXISTING = 3u;
inline constexpr DWORD OPEN_ALWAYS = 4u;
inline constexpr DWORD TRUNCATE_EXISTING = 5u;
inline constexpr DWORD FILE_ATTRIBUTE_NORMAL = 0x00000080u;
inline constexpr DWORD FILE_ATTRIBUTE_DIRECTORY = 0x00000010u;
inline constexpr DWORD INVALID_FILE_ATTRIBUTES = 0xFFFFFFFFu;

// SetFilePointer move methods.
inline constexpr DWORD FILE_BEGIN = 0u;
inline constexpr DWORD FILE_CURRENT = 1u;
inline constexpr DWORD FILE_END = 2u;
inline constexpr DWORD INVALID_SET_FILE_POINTER = 0xFFFFFFFFu;

// GetLastError codes we translate (see errno.cpp).
inline constexpr DWORD ERROR_SUCCESS = 0u;
inline constexpr DWORD ERROR_FILE_NOT_FOUND = 2u;
inline constexpr DWORD ERROR_PATH_NOT_FOUND = 3u;
inline constexpr DWORD ERROR_ACCESS_DENIED = 5u;
inline constexpr DWORD ERROR_INVALID_HANDLE = 6u;
inline constexpr DWORD ERROR_NOT_ENOUGH_MEMORY = 8u;
inline constexpr DWORD ERROR_OUT_OF_MEMORY = 14u;
inline constexpr DWORD ERROR_NO_MORE_FILES = 18u;
inline constexpr DWORD ERROR_WRITE_PROTECT = 19u;
inline constexpr DWORD ERROR_NOT_READY = 21u;
inline constexpr DWORD ERROR_SHARING_VIOLATION = 32u;
inline constexpr DWORD ERROR_LOCK_VIOLATION = 33u;
inline constexpr DWORD ERROR_HANDLE_EOF = 38u;
inline constexpr DWORD ERROR_NOT_SUPPORTED = 50u;
inline constexpr DWORD ERROR_FILE_EXISTS = 80u;
inline constexpr DWORD ERROR_INVALID_PARAMETER = 87u;
inline constexpr DWORD ERROR_BROKEN_PIPE = 109u;
inline constexpr DWORD ERROR_DISK_FULL = 112u;
inline constexpr DWORD ERROR_INVALID_NAME = 123u;
inline constexpr DWORD ERROR_DIR_NOT_EMPTY = 145u;
inline constexpr DWORD ERROR_BAD_PATHNAME = 161u;
inline constexpr DWORD ERROR_ALREADY_EXISTS = 183u;
inline constexpr DWORD ERROR_FILENAME_EXCED_RANGE = 206u;
inline constexpr DWORD ERROR_DIRECTORY = 267u;

// CRITICAL_SECTION: opaque storage, layout is OS-private.  64 bytes is
// deliberately generous for ARM WinCE and must be confirmed by
// on-device measurement before shrinking (same storage as crt).
struct CRITICAL_SECTION {
  void *opaque[16];
};

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#if defined(__WINCE__)
#define LIBC_WINCE_API __declspec(dllimport)
#else
#define LIBC_WINCE_API
#endif

extern "C" {

// Process / termination.  There is no ExitProcess; see exit.cpp.
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
TerminateProcess(LIBC_NAMESPACE::wince::HANDLE process,
                 LIBC_NAMESPACE::wince::DWORD exit_code); // @544
LIBC_WINCE_API void
ExitThread(LIBC_NAMESPACE::wince::DWORD exit_code); // @6
LIBC_WINCE_API void RaiseException(LIBC_NAMESPACE::wince::DWORD code,
                                   LIBC_NAMESPACE::wince::DWORD flags,
                                   LIBC_NAMESPACE::wince::DWORD nargs,
                                   const uintptr_t *args); // @543
LIBC_WINCE_API void Sleep(LIBC_NAMESPACE::wince::DWORD milliseconds); // @496
LIBC_WINCE_API void
OutputDebugStringW(const LIBC_NAMESPACE::wince::WCHAR *str); // @541

// Errors.
LIBC_WINCE_API LIBC_NAMESPACE::wince::DWORD GetLastError(void); // @516
LIBC_WINCE_API void
SetLastError(LIBC_NAMESPACE::wince::DWORD code); // @517

// Virtual memory.
LIBC_WINCE_API void *VirtualAlloc(void *addr, size_t size,
                                  LIBC_NAMESPACE::wince::DWORD alloc_type,
                                  LIBC_NAMESPACE::wince::DWORD protect); // @524
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
VirtualFree(void *addr, size_t size,
            LIBC_NAMESPACE::wince::DWORD free_type); // @525

// Files.
LIBC_WINCE_API LIBC_NAMESPACE::wince::HANDLE
CreateFileW(const LIBC_NAMESPACE::wince::WCHAR *name,
            LIBC_NAMESPACE::wince::DWORD access,
            LIBC_NAMESPACE::wince::DWORD share, void *security,
            LIBC_NAMESPACE::wince::DWORD disposition,
            LIBC_NAMESPACE::wince::DWORD attrs,
            LIBC_NAMESPACE::wince::HANDLE template_file); // @168
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
ReadFile(LIBC_NAMESPACE::wince::HANDLE file, void *buf,
         LIBC_NAMESPACE::wince::DWORD to_read,
         LIBC_NAMESPACE::wince::DWORD *nread, void *overlapped); // @170
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
WriteFile(LIBC_NAMESPACE::wince::HANDLE file, const void *buf,
          LIBC_NAMESPACE::wince::DWORD to_write,
          LIBC_NAMESPACE::wince::DWORD *nwritten, void *overlapped); // @171
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
CloseHandle(LIBC_NAMESPACE::wince::HANDLE handle); // @553
LIBC_WINCE_API LIBC_NAMESPACE::wince::DWORD
SetFilePointer(LIBC_NAMESPACE::wince::HANDLE file, int32_t distance_low,
               int32_t *distance_high,
               LIBC_NAMESPACE::wince::DWORD move_method); // @173
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
FlushFileBuffers(LIBC_NAMESPACE::wince::HANDLE file); // @175
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
DeleteFileW(const LIBC_NAMESPACE::wince::WCHAR *name); // @165
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
MoveFileW(const LIBC_NAMESPACE::wince::WCHAR *old_name,
          const LIBC_NAMESPACE::wince::WCHAR *new_name); // @163
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
RemoveDirectoryW(const LIBC_NAMESPACE::wince::WCHAR *name); // @161
LIBC_WINCE_API LIBC_NAMESPACE::wince::DWORD
GetFileAttributesW(const LIBC_NAMESPACE::wince::WCHAR *name); // @166

// Time.  FILETIME is 100ns ticks since 1601-01-01 UTC, split into
// low/high 32-bit halves.
struct WINCE_FILETIME {
  LIBC_NAMESPACE::wince::DWORD low;
  LIBC_NAMESPACE::wince::DWORD high;
};
LIBC_WINCE_API void GetSystemTimeAsFileTime(WINCE_FILETIME *ft); // @2536
LIBC_WINCE_API LIBC_NAMESPACE::wince::DWORD GetTickCount(void);  // @535
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
QueryPerformanceCounter(int64_t *count); // @538
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
QueryPerformanceFrequency(int64_t *freq); // @539

// Synchronisation.
LIBC_WINCE_API void InitializeCriticalSection(
    LIBC_NAMESPACE::wince::CRITICAL_SECTION *cs); // @2
LIBC_WINCE_API void
DeleteCriticalSection(LIBC_NAMESPACE::wince::CRITICAL_SECTION *cs); // @3
LIBC_WINCE_API void
EnterCriticalSection(LIBC_NAMESPACE::wince::CRITICAL_SECTION *cs); // @4
LIBC_WINCE_API void
LeaveCriticalSection(LIBC_NAMESPACE::wince::CRITICAL_SECTION *cs); // @5
LIBC_WINCE_API int32_t
InterlockedExchange(volatile int32_t *target, int32_t value); // @12
LIBC_WINCE_API int32_t InterlockedCompareExchange(volatile int32_t *target,
                                                  int32_t exchange,
                                                  int32_t comparand); // @1492

// UTF-16 <-> UTF-8 boundary conversion, provided by the crt archive
// (wince-sysroot/crt/utfconv.c) for now; the implementation moves
// into this OS layer in a later migration stage.  Internal encoding
// is UTF-8, the OS boundary is UTF-16.  Invalid input produces
// U+FFFD and conversion continues.
size_t __wince_utf8_to_utf16_len(const char *src);
size_t __wince_utf8_to_utf16(uint16_t *dst, size_t dst_cap, const char *src);
size_t __wince_utf16_to_utf8_len(const uint16_t *src);
size_t __wince_utf16_to_utf8(char *dst, size_t dst_cap, const uint16_t *src);

} // extern "C"

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_API_H
