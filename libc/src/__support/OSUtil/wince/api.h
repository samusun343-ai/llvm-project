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
inline constexpr DWORD PAGE_READONLY = 0x02u;
inline constexpr DWORD PAGE_READWRITE = 0x04u;
inline constexpr DWORD PAGE_EXECUTE_READWRITE = 0x40u;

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
inline constexpr DWORD FILE_ATTRIBUTE_READONLY = 0x00000001u;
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

// EventModify actions and the infinite wait timeout.
inline constexpr DWORD EVENT_RESET = 1u;
inline constexpr DWORD EVENT_PULSE = 2u;
inline constexpr DWORD EVENT_SET = 3u;
inline constexpr DWORD WAIT_INFINITE = 0xFFFFFFFFu;
inline constexpr DWORD WAIT_OBJECT_0 = 0u;
inline constexpr DWORD WAIT_TIMEOUT = 258u;

// MEMORY_BASIC_INFORMATION in the Win32 contract layout.  The
// pthread layer walks the allocation containing the current stack
// pointer to learn the thread's stack extent for emutls
// registration; whether WinCE fills every field identically is
// unmeasured, so callers validate and fall back to an estimate.
struct MEMORY_BASIC_INFORMATION {
  void *base_address;
  void *allocation_base;
  DWORD allocation_protect;
  size_t region_size;
  DWORD state;
  DWORD protect;
  DWORD type;
};

// STARTUPINFO / PROCESS_INFORMATION in the Win32 contract layout
// (cb is the struct size; the std-handle fields are unused on CE,
// where there are no std handles -- spawn stdio travels in the
// descriptor, see process.h).
struct WINCE_STARTUPINFO {
  DWORD cb;
  WCHAR *reserved;
  WCHAR *desktop;
  WCHAR *title;
  DWORD x, y, x_size, y_size;
  DWORD x_count_chars, y_count_chars;
  DWORD fill_attribute;
  DWORD flags;
  uint16_t show_window;
  uint16_t reserved2_count;
  unsigned char *reserved2;
  HANDLE std_input;
  HANDLE std_output;
  HANDLE std_error;
};
struct WINCE_PROCESS_INFORMATION {
  HANDLE process;
  HANDLE thread;
  DWORD process_id;
  DWORD thread_id;
};

// ws2.dll socket types (stage L5, design/socket.md).  The device
// entry points are declared below under __wince_ws2_* names: the
// POSIX names (socket, bind, select, ...) are the libc entrypoints
// themselves, so the imports must not share them.  Renaming is free
// because ws2.def imports by ordinal NONAME -- the .def name is
// purely the local symbol.  Only the subset the socket layer calls
// is declared; notably absent from the device (82 exports checked
// against the generated ws2.def, ordinal numbers only):
// inet_pton, inet_ntop, poll, gai_strerror, WSADuplicateSocket.
// gethostbyname/getservbyname exist but are not imported: the
// socket layer synthesises hostent/servent over getaddrinfo.
using WINCE_SOCKET = uint32_t; // pointer-sized on the 32-bit target
inline constexpr WINCE_SOCKET WINCE_INVALID_SOCKET = ~WINCE_SOCKET(0);
inline constexpr int WINCE_SOCKET_ERROR = -1;
// WSADATA: opaque.  The desktop layout is ~400 bytes; the CE layout
// is unmeasured, so reserve a generous 1024 bytes and never read
// fields back (only WSAStartup's return code matters here).
struct WINCE_WSADATA {
  unsigned char opaque[1024];
};
// Winsock fd_set: count + array of SOCKETs (NOT the POSIX bitmask;
// the socket layer translates).  Device FD_SETSIZE is taken as 64.
inline constexpr int WINCE_FD_SETSIZE = 64;
struct WINCE_FD_SET {
  unsigned int fd_count;
  WINCE_SOCKET fd_array[WINCE_FD_SETSIZE];
};
// Device addrinfo (ADDRINFOA layout): ai_canonname comes BEFORE
// ai_addr, unlike the POSIX struct.  The socket layer translates
// into its own allocation; never expose this.
struct WINCE_ADDRINFO {
  int ai_flags;
  int ai_family;
  int ai_socktype;
  int ai_protocol;
  size_t ai_addrlen;
  char *ai_canonname;
  void *ai_addr; // struct sockaddr, device layout == public layout
  WINCE_ADDRINFO *ai_next;
};
// Device timeval for ws2 select: two 32-bit longs.  The public
// struct timeval has a 64-bit tv_sec, so it must never be passed
// to the device directly (the socket layer converts).
struct WINCE_TIMEVAL {
  int32_t tv_sec;
  int32_t tv_usec;
};
// Device time zone (stage L6): SYSTEMTIME / TIME_ZONE_INFORMATION in
// the standard Win32 contract layout.  Bias and the standard/daylight
// biases are minutes added to local time to get UTC; the date wDay is
// the occurrence within the month (1..5, 5 = last), wMonth 0 means no
// DST.  GetTimeZoneInformation returns TIME_ZONE_ID_UNKNOWN/STANDARD/
// DAYLIGHT (0/1/2) or 0xFFFFFFFF on failure.  The layout is the same
// basis as FIND_DATA above and is QEMU-unverified (design/locale.md).
struct WINCE_SYSTEMTIME {
  uint16_t year, month, day_of_week, day;
  uint16_t hour, minute, second, milliseconds;
};
struct WINCE_TIME_ZONE_INFORMATION {
  int32_t bias;
  WCHAR standard_name[32];
  WINCE_SYSTEMTIME standard_date;
  int32_t standard_bias;
  WCHAR daylight_name[32];
  WINCE_SYSTEMTIME daylight_date;
  int32_t daylight_bias;
};

// ioctlsocket commands (Winsock contract values).
inline constexpr uint32_t WINCE_FIONBIO = 0x8004667Eu;
inline constexpr uint32_t WINCE_FIONREAD = 0x4004667Fu;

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

struct WINCE_FILETIME {
  LIBC_NAMESPACE::wince::DWORD low;
  LIBC_NAMESPACE::wince::DWORD high;
};

// Find-data in the Windows CE layout, which differs from desktop
// Win32: a single oid word where the desktop has two reserved words
// and no alternate file name (measured on device, QEMU posix-run9:
// the desktop layout cut the first two characters off every name).
// file_name is 260 UTF-16 units; the whole struct is 560 bytes.
struct FIND_DATA {
  LIBC_NAMESPACE::wince::DWORD file_attributes;
  WINCE_FILETIME creation_time;
  WINCE_FILETIME last_access_time;
  WINCE_FILETIME last_write_time;
  LIBC_NAMESPACE::wince::DWORD file_size_high;
  LIBC_NAMESPACE::wince::DWORD file_size_low;
  LIBC_NAMESPACE::wince::DWORD oid;
  LIBC_NAMESPACE::wince::WCHAR file_name[260];
};
static_assert(sizeof(FIND_DATA) == 560, "CE FIND_DATA size");
// The CE layout carries one trailing DWORD past the desktop
// fields (measured on device, QEMU probe28 2026-12-13: the call
// writes 56 bytes, the last word 0xFFFFFFFF).  With the 52-byte
// desktop layout that write corrupts the caller's stack frame --
// stat/fstat/_filelength hung on device.  Same shape as FIND_DATA's
// oid word.
struct BY_HANDLE_FILE_INFORMATION {
  LIBC_NAMESPACE::wince::DWORD file_attributes;
  WINCE_FILETIME creation_time;
  WINCE_FILETIME last_access_time;
  WINCE_FILETIME last_write_time;
  LIBC_NAMESPACE::wince::DWORD volume_serial_number;
  LIBC_NAMESPACE::wince::DWORD file_size_high;
  LIBC_NAMESPACE::wince::DWORD file_size_low;
  LIBC_NAMESPACE::wince::DWORD number_of_links;
  LIBC_NAMESPACE::wince::DWORD file_index_high;
  LIBC_NAMESPACE::wince::DWORD file_index_low;
  LIBC_NAMESPACE::wince::DWORD oid;
};
static_assert(sizeof(BY_HANDLE_FILE_INFORMATION) == 56,
              "CE BY_HANDLE_FILE_INFORMATION size");

LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
CreateDirectoryW(const LIBC_NAMESPACE::wince::WCHAR *name,
                 void *security); // @160
LIBC_WINCE_API LIBC_NAMESPACE::wince::HANDLE
FindFirstFileW(const LIBC_NAMESPACE::wince::WCHAR *pattern,
               FIND_DATA *find_data); // @167
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
FindNextFileW(LIBC_NAMESPACE::wince::HANDLE find,
              FIND_DATA *find_data); // @181
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
FindClose(LIBC_NAMESPACE::wince::HANDLE find); // @180
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
SetFileAttributesW(const LIBC_NAMESPACE::wince::WCHAR *name,
                   LIBC_NAMESPACE::wince::DWORD attrs); // @169
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL GetFileInformationByHandle(
    LIBC_NAMESPACE::wince::HANDLE file,
    BY_HANDLE_FILE_INFORMATION *info); // @174
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
GetFileTime(LIBC_NAMESPACE::wince::HANDLE file, WINCE_FILETIME *creation,
            WINCE_FILETIME *last_access,
            WINCE_FILETIME *last_write); // @176
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
SetFileTime(LIBC_NAMESPACE::wince::HANDLE file,
            const WINCE_FILETIME *creation,
            const WINCE_FILETIME *last_access,
            const WINCE_FILETIME *last_write); // @177
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
SetEndOfFile(LIBC_NAMESPACE::wince::HANDLE file); // @178
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
GetDiskFreeSpaceExW(const LIBC_NAMESPACE::wince::WCHAR *directory,
                    uint64_t *free_available, uint64_t *total_bytes,
                    uint64_t *total_free); // @184
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
VirtualProtect(void *addr, size_t size,
               LIBC_NAMESPACE::wince::DWORD new_protect,
               LIBC_NAMESPACE::wince::DWORD *old_protect); // @526
LIBC_WINCE_API LIBC_NAMESPACE::wince::HANDLE
LoadLibraryW(const LIBC_NAMESPACE::wince::WCHAR *name); // @528
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
FreeLibrary(LIBC_NAMESPACE::wince::HANDLE module); // @529
LIBC_WINCE_API void *
GetProcAddressW(LIBC_NAMESPACE::wince::HANDLE module,
                const LIBC_NAMESPACE::wince::WCHAR *name); // @530
LIBC_WINCE_API void *
GetProcAddressA(LIBC_NAMESPACE::wince::HANDLE module,
                const char *name); // @1230
LIBC_WINCE_API LIBC_NAMESPACE::wince::HANDLE
GetModuleHandleW(const LIBC_NAMESPACE::wince::WCHAR *name); // @1177
LIBC_WINCE_API LIBC_NAMESPACE::wince::DWORD GetModuleFileNameW(
    LIBC_NAMESPACE::wince::HANDLE module,
    LIBC_NAMESPACE::wince::WCHAR *name,
    LIBC_NAMESPACE::wince::DWORD size); // @537
// The calling process's native command line.  On CE this is the
// arguments only -- CreateProcessW takes the program name
// separately, so unlike desktop Windows the string does not start
// with argv[0] and is empty for a process started with no
// arguments.  System-owned storage; must not be freed.
LIBC_WINCE_API LIBC_NAMESPACE::wince::WCHAR *GetCommandLineW(void); // @1231
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL GetExitCodeProcess(
    LIBC_NAMESPACE::wince::HANDLE process,
    LIBC_NAMESPACE::wince::DWORD *code); // @519
LIBC_WINCE_API LIBC_NAMESPACE::wince::DWORD
GetTempPathW(LIBC_NAMESPACE::wince::DWORD size,
             LIBC_NAMESPACE::wince::WCHAR *path); // @162
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL CreateProcessW(
    const LIBC_NAMESPACE::wince::WCHAR *app_name,
    LIBC_NAMESPACE::wince::WCHAR *cmd_line, void *proc_attrs,
    void *thread_attrs, LIBC_NAMESPACE::wince::BOOL inherit_handles,
    LIBC_NAMESPACE::wince::DWORD flags, void *environment,
    const LIBC_NAMESPACE::wince::WCHAR *cur_dir,
    LIBC_NAMESPACE::wince::WINCE_STARTUPINFO *startup,
    LIBC_NAMESPACE::wince::WINCE_PROCESS_INFORMATION *info); // @493
// Device CSPRNG: each call yields 32 fresh bits, 0 on success.
LIBC_WINCE_API int rand_s(unsigned int *value); // @2655

// Time.  FILETIME is 100ns ticks since 1601-01-01 UTC, split into
// low/high 32-bit halves (struct WINCE_FILETIME above).
LIBC_WINCE_API void GetSystemTimeAsFileTime(WINCE_FILETIME *ft); // @2536
LIBC_WINCE_API LIBC_NAMESPACE::wince::DWORD GetTickCount(void);  // @535
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
QueryPerformanceCounter(int64_t *count); // @538
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
QueryPerformanceFrequency(int64_t *freq); // @539
// Named/unnamed semaphores and mutexes (ordinals already in
// coredll.def): the backing for POSIX sem_* and for cross-process
// rendezvous locks (mkfifo/AF_UNIX marker files).
LIBC_WINCE_API LIBC_NAMESPACE::wince::HANDLE CreateSemaphoreW(
    void *security, int32_t initial_count, int32_t maximum_count,
    const LIBC_NAMESPACE::wince::WCHAR *name); // @1238
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL ReleaseSemaphore(
    LIBC_NAMESPACE::wince::HANDLE semaphore, int32_t release_count,
    int32_t *previous_count); // @1239
LIBC_WINCE_API LIBC_NAMESPACE::wince::HANDLE
CreateMutexW(void *security, LIBC_NAMESPACE::wince::BOOL initial_owner,
             const LIBC_NAMESPACE::wince::WCHAR *name); // @555
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
ReleaseMutex(LIBC_NAMESPACE::wince::HANDLE mutex); // @556
LIBC_WINCE_API LIBC_NAMESPACE::wince::DWORD WaitForMultipleObjects(
    LIBC_NAMESPACE::wince::DWORD count,
    const LIBC_NAMESPACE::wince::HANDLE *handles,
    LIBC_NAMESPACE::wince::BOOL wait_all,
    LIBC_NAMESPACE::wince::DWORD timeout_ms); // @498
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL DuplicateHandle(
    LIBC_NAMESPACE::wince::HANDLE source_process,
    LIBC_NAMESPACE::wince::HANDLE source,
    LIBC_NAMESPACE::wince::HANDLE target_process,
    LIBC_NAMESPACE::wince::HANDLE *target,
    LIBC_NAMESPACE::wince::DWORD access,
    LIBC_NAMESPACE::wince::BOOL inherit,
    LIBC_NAMESPACE::wince::DWORD options); // @1535
LIBC_WINCE_API LIBC_NAMESPACE::wince::HANDLE CreateFileMappingW(
    LIBC_NAMESPACE::wince::HANDLE file, void *security,
    LIBC_NAMESPACE::wince::DWORD protect,
    LIBC_NAMESPACE::wince::DWORD maximum_size_high,
    LIBC_NAMESPACE::wince::DWORD maximum_size_low,
    const LIBC_NAMESPACE::wince::WCHAR *name); // @548
LIBC_WINCE_API void *MapViewOfFile(
    LIBC_NAMESPACE::wince::HANDLE mapping,
    LIBC_NAMESPACE::wince::DWORD access,
    LIBC_NAMESPACE::wince::DWORD offset_high,
    LIBC_NAMESPACE::wince::DWORD offset_low, size_t bytes); // @549
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
UnmapViewOfFile(const void *base); // @550
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
FlushViewOfFile(const void *base, size_t bytes); // @551

LIBC_WINCE_API LIBC_NAMESPACE::wince::DWORD GetTimeZoneInformation(
    LIBC_NAMESPACE::wince::WINCE_TIME_ZONE_INFORMATION *info); // @27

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
LIBC_WINCE_API int32_t
TryEnterCriticalSection(LIBC_NAMESPACE::wince::CRITICAL_SECTION *cs); // @1233
LIBC_WINCE_API int32_t
InterlockedDecrement(volatile int32_t *target); // @11
LIBC_WINCE_API int32_t
InterlockedIncrement(volatile int32_t *target); // @10

// Threads and events.  There is no SetEvent: EventModify with
// action 3 is the set operation (1=reset, 2=pulse).
LIBC_WINCE_API LIBC_NAMESPACE::wince::HANDLE
CreateThread(void *security, size_t stack_size,
             LIBC_NAMESPACE::wince::DWORD (*start)(void *), void *param,
             LIBC_NAMESPACE::wince::DWORD flags,
             LIBC_NAMESPACE::wince::DWORD *thread_id); // @492
LIBC_WINCE_API LIBC_NAMESPACE::wince::DWORD
WaitForSingleObject(LIBC_NAMESPACE::wince::HANDLE handle,
                    LIBC_NAMESPACE::wince::DWORD timeout_ms); // @497
LIBC_WINCE_API LIBC_NAMESPACE::wince::HANDLE
CreateEventW(void *security, LIBC_NAMESPACE::wince::BOOL manual_reset,
             LIBC_NAMESPACE::wince::BOOL initial_state,
             const LIBC_NAMESPACE::wince::WCHAR *name); // @495
LIBC_WINCE_API LIBC_NAMESPACE::wince::BOOL
EventModify(LIBC_NAMESPACE::wince::HANDLE event,
            LIBC_NAMESPACE::wince::DWORD action); // @494
LIBC_WINCE_API size_t
VirtualQuery(const void *addr,
             LIBC_NAMESPACE::wince::MEMORY_BASIC_INFORMATION *info,
             size_t info_size); // @527

// compiler-rt emutls thread registration (stack-range keyed; there
// is no TlsAlloc).  Returns an opaque handle, or NULL when the range
// overlaps an existing registration.
void *__wince_emutls_register_thread(void *stack_low, void *stack_high);
void __wince_emutls_unregister_thread(void *handle);

// UTF-16 <-> UTF-8 boundary conversion, provided by the crt archive
// (wince-sysroot/crt/utfconv.c) for now; the implementation moves
// into this OS layer in a later migration stage.  Internal encoding
// is UTF-8, the OS boundary is UTF-16.  Invalid input produces
// U+FFFD and conversion continues.
size_t __wince_utf8_to_utf16_len(const char *src);
size_t __wince_utf8_to_utf16(uint16_t *dst, size_t dst_cap, const char *src);
size_t __wince_utf16_to_utf8_len(const uint16_t *src);
size_t __wince_utf16_to_utf8(char *dst, size_t dst_cap, const uint16_t *src);

// ws2.dll entry points (ordinals from the generated ws2.def; the
// import library generated from that .def binds these names).
LIBC_WINCE_API int __wince_ws2_WSAStartup(
    uint16_t version, LIBC_NAMESPACE::wince::WINCE_WSADATA *data); // ws2 @38
LIBC_WINCE_API int __wince_ws2_WSACleanup(void);                   // ws2 @8
LIBC_WINCE_API int __wince_ws2_WSAGetLastError(void);              // ws2 @17
LIBC_WINCE_API LIBC_NAMESPACE::wince::WINCE_SOCKET
__wince_ws2_socket(int af, int type, int protocol); // ws2 @82
LIBC_WINCE_API int __wince_ws2_closesocket(
    LIBC_NAMESPACE::wince::WINCE_SOCKET s); // ws2 @49
LIBC_WINCE_API int
__wince_ws2_bind(LIBC_NAMESPACE::wince::WINCE_SOCKET s, const void *addr,
                 int addrlen); // ws2 @48
LIBC_WINCE_API int __wince_ws2_listen(LIBC_NAMESPACE::wince::WINCE_SOCKET s,
                                      int backlog); // ws2 @71
LIBC_WINCE_API LIBC_NAMESPACE::wince::WINCE_SOCKET
__wince_ws2_accept(LIBC_NAMESPACE::wince::WINCE_SOCKET s, void *addr,
                   int *addrlen); // ws2 @47
LIBC_WINCE_API int
__wince_ws2_connect(LIBC_NAMESPACE::wince::WINCE_SOCKET s, const void *addr,
                    int addrlen); // ws2 @50
LIBC_WINCE_API int __wince_ws2_send(LIBC_NAMESPACE::wince::WINCE_SOCKET s,
                                    const char *buf, int len,
                                    int flags); // ws2 @77
LIBC_WINCE_API int __wince_ws2_recv(LIBC_NAMESPACE::wince::WINCE_SOCKET s,
                                    char *buf, int len,
                                    int flags); // ws2 @74
LIBC_WINCE_API int __wince_ws2_sendto(LIBC_NAMESPACE::wince::WINCE_SOCKET s,
                                      const char *buf, int len, int flags,
                                      const void *addr,
                                      int addrlen); // ws2 @78
LIBC_WINCE_API int __wince_ws2_recvfrom(LIBC_NAMESPACE::wince::WINCE_SOCKET s,
                                        char *buf, int len, int flags,
                                        void *addr, int *addrlen); // ws2 @75
LIBC_WINCE_API int __wince_ws2_shutdown(LIBC_NAMESPACE::wince::WINCE_SOCKET s,
                                        int how); // ws2 @81
LIBC_WINCE_API int __wince_ws2_setsockopt(
    LIBC_NAMESPACE::wince::WINCE_SOCKET s, int level, int optname,
    const char *optval, int optlen); // ws2 @80
LIBC_WINCE_API int __wince_ws2_getsockopt(
    LIBC_NAMESPACE::wince::WINCE_SOCKET s, int level, int optname,
    char *optval, int *optlen); // ws2 @63
LIBC_WINCE_API int __wince_ws2_getsockname(
    LIBC_NAMESPACE::wince::WINCE_SOCKET s, void *addr,
    int *addrlen); // ws2 @62
LIBC_WINCE_API int __wince_ws2_getpeername(
    LIBC_NAMESPACE::wince::WINCE_SOCKET s, void *addr,
    int *addrlen); // ws2 @57
LIBC_WINCE_API int __wince_ws2_select(
    int nfds, LIBC_NAMESPACE::wince::WINCE_FD_SET *readfds,
    LIBC_NAMESPACE::wince::WINCE_FD_SET *writefds,
    LIBC_NAMESPACE::wince::WINCE_FD_SET *exceptfds,
    const LIBC_NAMESPACE::wince::WINCE_TIMEVAL *timeout); // ws2 @76
LIBC_WINCE_API int __wince_ws2_ioctlsocket(
    LIBC_NAMESPACE::wince::WINCE_SOCKET s, long cmd,
    unsigned long *argp); // ws2 @70
LIBC_WINCE_API int __wince_ws2_getaddrinfo(
    const char *node, const char *service,
    const LIBC_NAMESPACE::wince::WINCE_ADDRINFO *hints,
    LIBC_NAMESPACE::wince::WINCE_ADDRINFO **res); // ws2 @52
LIBC_WINCE_API void __wince_ws2_freeaddrinfo(
    LIBC_NAMESPACE::wince::WINCE_ADDRINFO *res); // ws2 @51
LIBC_WINCE_API int __wince_ws2_getnameinfo(const void *addr, int addrlen,
                                           char *host, int hostlen,
                                           char *serv, int servlen,
                                           int flags); // ws2 @56
LIBC_WINCE_API int __wince_ws2_gethostname(char *name,
                                           int namelen); // ws2 @55

} // extern "C"

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_API_H
