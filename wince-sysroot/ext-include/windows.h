/*===-- windows.h - WinCE minimal OS API surface ------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * A small, clean-room subset of the Win32/WinCE API surface for
 * portable code that includes <windows.h> when it sees _WIN32
 * (zlib's UNDER_CE path, Lua's Windows path, SQLite's Win32 VFS,
 * and OSS generally).  This is NOT an SDK header and does not try
 * to be one: only entry points whose existence (and coredll
 * ordinal, in the trailing comment) was verified 2026-12-12
 * against the device-generated coredll.def are declared, with
 * signatures following the long-standing public Win32 contract.
 * No Microsoft SDK/ROM/Platform Builder material was consulted.
 * The generated per-device SDK headers remain the full surface;
 * this header is the always-available floor.
 *
 * WinCE is Unicode-only, so UNICODE/_UNICODE are defined here and
 * the generic names map to the W entry points.  Entry points that
 * do not exist on this device are deliberately NOT declared, so
 * using them is a compile error instead of a link surprise:
 * ExitProcess, SetEvent/ResetEvent (use EventModify, action
 * 3=set/1=reset/2=pulse), TlsAlloc/TlsFree, GetCurrentThreadId,
 * GetCurrentProcessId, GetStdHandle/SetStdHandle, FormatMessageA,
 * OutputDebugStringA, GetCommandLineA.  GetProcAddress exists
 * only as GetProcAddressA (@1230, ANSI name, desktop-style) and
 * GetProcAddressW (@530, UTF-16 name); the generic name maps to A.
 *
 * Do not include this header together with crt/wince_api.h (the
 * internal declaration set); they declare the same entry points
 * with internal type names.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_WINDOWS_H
#define _WINCE_LIBCMIN_WINDOWS_H

#include <stddef.h>
#include <stdint.h>

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

/* Calling-convention spellings.  On ARM Windows CE there is one
 * calling convention; __stdcall/__cdecl are accepted and ignored
 * by the compiler (WinCEARMTargetInfo::checkCallingConvention),
 * exactly as MSVC treats them on ARM.  Defining WINAPI as
 * __stdcall keeps MSVC-style declarations source-compatible. */
#ifndef WINAPI
#define WINAPI __stdcall
#endif
#ifndef CALLBACK
#define CALLBACK __stdcall
#endif
#ifndef APIENTRY
#define APIENTRY WINAPI
#endif
#ifndef WINAPIV
#define WINAPIV __cdecl
#endif
#ifndef PASCAL
#define PASCAL __stdcall
#endif
#ifndef FAR
#define FAR
#endif
#ifndef NEAR
#define NEAR
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef void *HANDLE;
typedef void *HMODULE;
typedef void *HINSTANCE;
typedef void *HWND;
typedef uint32_t DWORD;
typedef int32_t BOOL;
typedef uint16_t WORD;
typedef uint8_t BYTE;
typedef uint16_t WCHAR;
typedef WCHAR TCHAR;
typedef char CHAR;
typedef unsigned int UINT;
typedef int32_t LONG;
typedef uint32_t ULONG;
typedef int16_t SHORT;
typedef uint16_t USHORT;
typedef void *LPVOID;
typedef const void *LPCVOID;
typedef char *LPSTR;
typedef const char *LPCSTR;
typedef WCHAR *LPWSTR;
typedef const WCHAR *LPCWSTR;
typedef TCHAR *LPTSTR;
typedef const TCHAR *LPCTSTR;
typedef intptr_t INT_PTR;
typedef uintptr_t UINT_PTR;
typedef intptr_t LONG_PTR;
typedef uintptr_t ULONG_PTR;
typedef ULONG_PTR DWORD_PTR;
typedef size_t SIZE_T;

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#define MAX_PATH 260
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define INFINITE 0xFFFFFFFFu
#define WAIT_OBJECT_0 0u
#define WAIT_TIMEOUT 258u
#define WAIT_FAILED 0xFFFFFFFFu

#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 0x00000001u
#define FILE_SHARE_WRITE 0x00000002u
/* No FILE_SHARE_DELETE on CE: CreateFileW rejects the desktop bit
 * (measured on device; see crt/wince_api.h).  Not defined here. */
#define CREATE_NEW 1u
#define CREATE_ALWAYS 2u
#define OPEN_EXISTING 3u
#define OPEN_ALWAYS 4u
#define TRUNCATE_EXISTING 5u
#define FILE_ATTRIBUTE_READONLY 0x00000001u
#define FILE_ATTRIBUTE_HIDDEN 0x00000002u
#define FILE_ATTRIBUTE_SYSTEM 0x00000004u
#define FILE_ATTRIBUTE_DIRECTORY 0x00000010u
#define FILE_ATTRIBUTE_ARCHIVE 0x00000020u
#define FILE_ATTRIBUTE_NORMAL 0x00000080u
#define INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu
#define FILE_BEGIN 0u
#define FILE_CURRENT 1u
#define FILE_END 2u
#define INVALID_SET_FILE_POINTER 0xFFFFFFFFu
#define INVALID_FILE_SIZE 0xFFFFFFFFu

#define MEM_COMMIT 0x00001000u
#define MEM_RESERVE 0x00002000u
#define MEM_DECOMMIT 0x00004000u
#define MEM_RELEASE 0x00008000u
#define PAGE_NOACCESS 0x01u
#define PAGE_READONLY 0x02u
#define PAGE_READWRITE 0x04u
#define PAGE_EXECUTE_READWRITE 0x40u

#define FORMAT_MESSAGE_ALLOCATE_BUFFER 0x00000100u
#define FORMAT_MESSAGE_IGNORE_INSERTS 0x00000200u
#define FORMAT_MESSAGE_FROM_STRING 0x00000400u
#define FORMAT_MESSAGE_FROM_HMODULE 0x00000800u
#define FORMAT_MESSAGE_FROM_SYSTEM 0x00001000u
#define FORMAT_MESSAGE_ARGUMENT_ARRAY 0x00002000u

#define ERROR_SUCCESS 0u
#define ERROR_FILE_NOT_FOUND 2u
#define ERROR_PATH_NOT_FOUND 3u
#define ERROR_ACCESS_DENIED 5u
#define ERROR_INVALID_HANDLE 6u
#define ERROR_NOT_ENOUGH_MEMORY 8u
#define ERROR_OUT_OF_MEMORY 14u
#define ERROR_INVALID_PARAMETER 87u
#define ERROR_ALREADY_EXISTS 183u
#define ERROR_FILE_EXISTS 80u
#define CP_ACP 0u
#define CP_UTF8 65001u
#define FILE_MAP_WRITE 0x0002u
#define FILE_MAP_READ 0x0004u
#define FILE_MAP_ALL_ACCESS 0x001fu

typedef struct _FILETIME {
  DWORD dwLowDateTime;
  DWORD dwHighDateTime;
} FILETIME;
typedef union _LARGE_INTEGER {
  struct {
    DWORD LowPart;
    LONG HighPart;
  } u;
  int64_t QuadPart;
} LARGE_INTEGER;
typedef union _ULARGE_INTEGER {
  struct {
    DWORD LowPart;
    DWORD HighPart;
  } u;
  uint64_t QuadPart;
} ULARGE_INTEGER;

/* CE layout (differs from desktop: single dwOID, no alternate
 * name; measured, see crt/wince_api.h).  560 bytes total. */
typedef struct _WIN32_FIND_DATAW {
  DWORD dwFileAttributes;
  FILETIME ftCreationTime;
  FILETIME ftLastAccessTime;
  FILETIME ftLastWriteTime;
  DWORD nFileSizeHigh;
  DWORD nFileSizeLow;
  DWORD dwOID;
  WCHAR cFileName[MAX_PATH];
} WIN32_FIND_DATAW;
typedef WIN32_FIND_DATAW WIN32_FIND_DATA;
typedef struct _BY_HANDLE_FILE_INFORMATION {
  DWORD dwFileAttributes;
  FILETIME ftCreationTime;
  FILETIME ftLastAccessTime;
  FILETIME ftLastWriteTime;
  DWORD dwVolumeSerialNumber;
  DWORD nFileSizeHigh;
  DWORD nFileSizeLow;
  DWORD nNumberOfLinks;
  DWORD nFileIndexHigh;
  DWORD nFileIndexLow;
  DWORD dwOid; /* CE trailing word: 56 bytes total, measured on
                  device (QEMU probe28 2026-12-13). */
} BY_HANDLE_FILE_INFORMATION;
/* Opaque storage, generously sized (see crt/wince_api.h). */
typedef struct _CRITICAL_SECTION {
  void *_opaque[16];
} CRITICAL_SECTION;
typedef struct _SYSTEMTIME {
  WORD wYear;
  WORD wMonth;
  WORD wDayOfWeek;
  WORD wDay;
  WORD wHour;
  WORD wMinute;
  WORD wSecond;
  WORD wMilliseconds;
} SYSTEMTIME;
typedef struct _WIN32_FILE_ATTRIBUTE_DATA {
  DWORD dwFileAttributes;
  FILETIME ftCreationTime;
  FILETIME ftLastAccessTime;
  FILETIME ftLastWriteTime;
  DWORD nFileSizeHigh;
  DWORD nFileSizeLow;
} WIN32_FILE_ATTRIBUTE_DATA;
typedef struct _MEMORY_BASIC_INFORMATION {
  void *BaseAddress;
  void *AllocationBase;
  DWORD AllocationProtect;
  SIZE_T RegionSize;
  DWORD State;
  DWORD Protect;
  DWORD Type;
} MEMORY_BASIC_INFORMATION;

#if defined(__WINCE__)
#define WINCE_WINAPI __declspec(dllimport)
#else
#define WINCE_WINAPI
#endif

WINCE_WINAPI DWORD GetLastError(void);                  /* @516 */
WINCE_WINAPI void SetLastError(DWORD code);             /* @517 */
WINCE_WINAPI DWORD FormatMessageW(DWORD flags, LPCVOID source, DWORD message_id,
                                  DWORD language_id, LPWSTR buffer, DWORD size,
                                  void *arguments);     /* @234 */
WINCE_WINAPI HANDLE LocalFree(HANDLE memory);            /* @36 */
WINCE_WINAPI void Sleep(DWORD milliseconds);            /* @496 */
WINCE_WINAPI DWORD GetTickCount(void);                  /* @535 */
WINCE_WINAPI void OutputDebugStringW(LPCWSTR str);      /* @541 */
WINCE_WINAPI LPWSTR GetCommandLineW(void);              /* @1231 */
WINCE_WINAPI DWORD GetModuleFileNameW(HMODULE module, LPWSTR buf,
                                      DWORD buf_chars); /* @537 */
WINCE_WINAPI HMODULE GetModuleHandleW(LPCWSTR name);     /* @1177 */
WINCE_WINAPI BOOL TerminateProcess(HANDLE process, DWORD exit_code); /* @544 */
WINCE_WINAPI void ExitThread(DWORD exit_code);          /* @6 */
WINCE_WINAPI BOOL GetExitCodeProcess(HANDLE process, DWORD *code); /* @519 */
WINCE_WINAPI void RaiseException(DWORD code, DWORD flags, DWORD nargs,
                                 const ULONG_PTR *args); /* @543 */

WINCE_WINAPI void *VirtualAlloc(void *addr, SIZE_T size, DWORD alloc_type,
                                DWORD protect);         /* @524 */
WINCE_WINAPI BOOL VirtualFree(void *addr, SIZE_T size, DWORD free_type); /* @525 */
WINCE_WINAPI BOOL VirtualProtect(void *addr, SIZE_T size, DWORD new_protect,
                                 DWORD *old_protect);   /* @526 */
WINCE_WINAPI SIZE_T VirtualQuery(LPCVOID addr, MEMORY_BASIC_INFORMATION *info,
                                 SIZE_T info_size);     /* @527 */
WINCE_WINAPI HANDLE GetProcessHeap(void);               /* @50 */
WINCE_WINAPI void *HeapAlloc(HANDLE heap, DWORD flags, SIZE_T size); /* @46 */
WINCE_WINAPI void *HeapReAlloc(HANDLE heap, DWORD flags, void *ptr,
                               SIZE_T size);            /* @47 */
WINCE_WINAPI BOOL HeapFree(HANDLE heap, DWORD flags, void *ptr); /* @49 */
WINCE_WINAPI SIZE_T HeapSize(HANDLE heap, DWORD flags, LPCVOID ptr); /* @48 */

WINCE_WINAPI HANDLE CreateFileW(LPCWSTR name, DWORD access, DWORD share,
                                void *security, DWORD disposition, DWORD attrs,
                                HANDLE template_file);  /* @168 */
WINCE_WINAPI BOOL ReadFile(HANDLE file, void *buf, DWORD to_read,
                           DWORD *nread, void *overlapped); /* @170 */
WINCE_WINAPI BOOL WriteFile(HANDLE file, LPCVOID buf, DWORD to_write,
                            DWORD *nwritten, void *overlapped); /* @171 */
WINCE_WINAPI BOOL CloseHandle(HANDLE handle);           /* @553 */
WINCE_WINAPI DWORD SetFilePointer(HANDLE file, LONG distance_low,
                                  LONG *distance_high, DWORD move_method); /* @173 */
WINCE_WINAPI DWORD GetFileSize(HANDLE file, DWORD *size_high); /* @172 */
WINCE_WINAPI BOOL FlushFileBuffers(HANDLE file);        /* @175 */
WINCE_WINAPI BOOL DeleteFileW(LPCWSTR name);            /* @165 */
WINCE_WINAPI BOOL MoveFileW(LPCWSTR old_name, LPCWSTR new_name); /* @163 */
WINCE_WINAPI BOOL RemoveDirectoryW(LPCWSTR name);       /* @161 */
WINCE_WINAPI BOOL CreateDirectoryW(LPCWSTR name, void *security); /* @160 */
WINCE_WINAPI DWORD GetFileAttributesW(LPCWSTR name);    /* @166 */
WINCE_WINAPI BOOL SetFileAttributesW(LPCWSTR name, DWORD attrs); /* @169 */
WINCE_WINAPI HANDLE FindFirstFileW(LPCWSTR pattern,
                                   WIN32_FIND_DATAW *find_data); /* @167 */
WINCE_WINAPI BOOL FindNextFileW(HANDLE find, WIN32_FIND_DATAW *find_data); /* @181 */
WINCE_WINAPI BOOL FindClose(HANDLE find);               /* @180 */
WINCE_WINAPI BOOL GetFileInformationByHandle(
    HANDLE file, BY_HANDLE_FILE_INFORMATION *info);     /* @174 */
WINCE_WINAPI BOOL GetFileTime(HANDLE file, FILETIME *creation,
                              FILETIME *last_access, FILETIME *last_write); /* @176 */
WINCE_WINAPI BOOL SetFileTime(HANDLE file, const FILETIME *creation,
                              const FILETIME *last_access,
                              const FILETIME *last_write); /* @177 */
WINCE_WINAPI BOOL SetEndOfFile(HANDLE file);            /* @178 */
WINCE_WINAPI BOOL GetDiskFreeSpaceExW(LPCWSTR directory,
                                      ULARGE_INTEGER *free_available,
                                      ULARGE_INTEGER *total_bytes,
                                      ULARGE_INTEGER *total_free); /* @184 */

WINCE_WINAPI void InitializeCriticalSection(CRITICAL_SECTION *cs); /* @2 */
WINCE_WINAPI void DeleteCriticalSection(CRITICAL_SECTION *cs);     /* @3 */
WINCE_WINAPI void EnterCriticalSection(CRITICAL_SECTION *cs);      /* @4 */
WINCE_WINAPI void LeaveCriticalSection(CRITICAL_SECTION *cs);      /* @5 */
WINCE_WINAPI BOOL TryEnterCriticalSection(CRITICAL_SECTION *cs);   /* @1233 */
WINCE_WINAPI LONG InterlockedIncrement(volatile LONG *target);     /* @10 */
WINCE_WINAPI LONG InterlockedDecrement(volatile LONG *target);     /* @11 */
WINCE_WINAPI LONG InterlockedExchange(volatile LONG *target, LONG value); /* @12 */
WINCE_WINAPI LONG InterlockedCompareExchange(volatile LONG *target,
                                             LONG exchange, LONG comparand); /* @1492 */
WINCE_WINAPI HANDLE CreateThread(void *security, SIZE_T stack_size,
                                 DWORD (*start)(void *), void *param,
                                 DWORD flags, DWORD *thread_id); /* @492 */
WINCE_WINAPI DWORD WaitForSingleObject(HANDLE handle, DWORD timeout_ms); /* @497 */
WINCE_WINAPI HANDLE CreateEventW(void *security, BOOL manual_reset,
                                 BOOL initial_state, LPCWSTR name); /* @495 */
/* There is no SetEvent/ResetEvent: EventModify actions are
 * 1=reset, 2=pulse, 3=set. */
WINCE_WINAPI BOOL EventModify(HANDLE event, DWORD action); /* @494 */
WINCE_WINAPI HANDLE CreateSemaphoreW(void *security, LONG initial, LONG maximum,
                                     LPCWSTR name);     /* @1238 */
WINCE_WINAPI BOOL ReleaseSemaphore(HANDLE sem, LONG release_count,
                                   LONG *previous);     /* @1239 */
WINCE_WINAPI void *TlsGetValue(DWORD index);            /* @15 */
WINCE_WINAPI BOOL TlsSetValue(DWORD index, void *value); /* @16 */

WINCE_WINAPI HMODULE LoadLibraryW(LPCWSTR name);         /* @528 */
WINCE_WINAPI BOOL FreeLibrary(HMODULE module);          /* @529 */
WINCE_WINAPI void *GetProcAddressW(HMODULE module, LPCWSTR name); /* @530 */
WINCE_WINAPI void *GetProcAddressA(HMODULE module, LPCSTR name);  /* @1230 */

WINCE_WINAPI void GetSystemTimeAsFileTime(FILETIME *ft); /* @2536 */
WINCE_WINAPI BOOL QueryPerformanceCounter(LARGE_INTEGER *count); /* @538 */
WINCE_WINAPI BOOL QueryPerformanceFrequency(LARGE_INTEGER *freq); /* @539 */

WINCE_WINAPI int WideCharToMultiByte(UINT code_page, DWORD flags,
                                     LPCWSTR wide, int wide_chars,
                                     LPSTR multi, int multi_bytes,
                                     LPCSTR default_char, BOOL *used_default); /* @197 */
WINCE_WINAPI int MultiByteToWideChar(UINT code_page, DWORD flags,
                                     LPCSTR multi, int multi_bytes,
                                     LPWSTR wide, int wide_chars); /* @196 */
WINCE_WINAPI LPWSTR CharUpperW(LPWSTR str);             /* @224 */
WINCE_WINAPI LPWSTR CharLowerW(LPWSTR str);             /* @221 */
WINCE_WINAPI DWORD GetTempPathW(DWORD buf_chars, LPWSTR buf); /* @162 */
WINCE_WINAPI HANDLE CreateMutexW(void *security, BOOL initial_owner,
                                 LPCWSTR name);         /* @555 */
WINCE_WINAPI BOOL ReleaseMutex(HANDLE mutex);           /* @556 */
WINCE_WINAPI DWORD WaitForMultipleObjects(DWORD count, const HANDLE *handles,
                                         BOOL wait_all, DWORD timeout_ms); /* @498 */
WINCE_WINAPI HANDLE HeapCreate(DWORD options, SIZE_T initial_size,
                               SIZE_T maximum_size);    /* @44 */
WINCE_WINAPI BOOL HeapDestroy(HANDLE heap);             /* @45 */
WINCE_WINAPI BOOL HeapValidate(HANDLE heap, DWORD flags, LPCVOID ptr); /* @51 */
WINCE_WINAPI HANDLE CreateFileMappingW(HANDLE file, void *security,
                                       DWORD protect, DWORD size_high,
                                       DWORD size_low, LPCWSTR name); /* @548 */
WINCE_WINAPI void *MapViewOfFile(HANDLE mapping, DWORD access,
                                 DWORD offset_high, DWORD offset_low,
                                 SIZE_T bytes);         /* @549 */
WINCE_WINAPI BOOL UnmapViewOfFile(LPCVOID base);        /* @550 */
WINCE_WINAPI BOOL FlushViewOfFile(LPCVOID base, SIZE_T bytes); /* @551 */
WINCE_WINAPI BOOL DuplicateHandle(HANDLE source_process, HANDLE source,
                                  HANDLE target_process, HANDLE *target,
                                  DWORD access, BOOL inherit,
                                  DWORD options);       /* @1535 */
WINCE_WINAPI BOOL GetFileAttributesExW(LPCWSTR name, int info_level,
                                       void *info);     /* @1237 */
WINCE_WINAPI void GetSystemTime(SYSTEMTIME *time);      /* @25 */
WINCE_WINAPI void GetLocalTime(SYSTEMTIME *time);       /* @23 */
WINCE_WINAPI BOOL SystemTimeToFileTime(const SYSTEMTIME *time,
                                       FILETIME *file_time); /* @19 */
WINCE_WINAPI BOOL FileTimeToSystemTime(const FILETIME *file_time,
                                       SYSTEMTIME *system_time); /* @20 */
WINCE_WINAPI BOOL FileTimeToLocalFileTime(const FILETIME *file_time,
                                          FILETIME *local_time); /* @21 */
WINCE_WINAPI BOOL LocalFileTimeToFileTime(const FILETIME *local_time,
                                          FILETIME *file_time); /* @22 */

/* Generic names map to the Unicode entry points (CE is
 * Unicode-only).  GetProcAddress is the exception: desktop code
 * passes an ANSI name, so it maps to the A entry point. */
#define CreateFile CreateFileW
#define DeleteFile DeleteFileW
#define MoveFile MoveFileW
#define GetFileAttributes GetFileAttributesW
#define SetFileAttributes SetFileAttributesW
#define CreateDirectory CreateDirectoryW
#define RemoveDirectory RemoveDirectoryW
#define FindFirstFile FindFirstFileW
#define FindNextFile FindNextFileW
#define GetModuleFileName GetModuleFileNameW
#define GetModuleHandle GetModuleHandleW
#define LoadLibrary LoadLibraryW
#define CreateEvent CreateEventW
#define CreateSemaphore CreateSemaphoreW
#define OutputDebugString OutputDebugStringW
#define FormatMessage FormatMessageW
#define GetCommandLine GetCommandLineW
#define GetDiskFreeSpaceEx GetDiskFreeSpaceExW
#define CharUpper CharUpperW
#define CharLower CharLowerW
#define GetTempPath GetTempPathW
#define CreateMutex CreateMutexW
#define CreateFileMapping CreateFileMappingW
#define GetFileAttributesEx GetFileAttributesExW
#define GetProcAddress GetProcAddressA

#ifdef __cplusplus
}
#endif
#endif
