//===-- wince_api.h - WinCE OS API declarations used by crt/libc -*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Minimal, self-contained declarations of the coredll entry points that
// crt0 and the Phase 1b minimal libc call directly. This is NOT a Win32
// SDK header: only the functions actually used are declared, with plain
// C types (no windows.h). Signatures follow the long-standing public
// Win32 API contract; no Microsoft SDK/ROM/Platform Builder material was
// consulted.
//
// Existence of each entry point (and its coredll ordinal, noted in the
// trailing comment) was verified 2026-12-12 against the device-generated
// coredll.def from the SDK generator (read-only reference; ordinal
// numbers only). Ordinals are device/sysroot data: the import library
// generated from that .def is what binds these names, so nothing here
// hard-codes an ordinal in code.
//
// Notably ABSENT from that .def (checked across all generated .def files):
//   ExitProcess, TlsAlloc, TlsFree, GetCurrentProcessId,
//   GetCurrentThreadId, GetProcAddress (only GetProcAddressW/A),
//   GetStdHandle/SetStdHandle, FormatMessageA, FlsAlloc, INIT_ONCE/SRWLOCK
//   entry points, CryptGenRandom, OutputDebugStringA, GetCommandLineA.
// Code in crt/ and libc-min/ must not assume any of those. See
// crt/README.md for the fallbacks chosen and what still needs on-device
// (QEMU) measurement.
//
//===----------------------------------------------------------------------===//

#ifndef _WINCE_CRT_WINCE_API_H
#define _WINCE_CRT_WINCE_API_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void *HANDLE;
typedef void *HMODULE;
typedef void *HINSTANCE;
typedef uint32_t DWORD;
typedef int32_t BOOL;
typedef uint16_t WORD;
typedef uint16_t WCHAR; /* UTF-16 code unit; wchar_t is 2 bytes on target */

#define WINCE_INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define WINCE_INFINITE 0xFFFFFFFFu

/* VirtualAlloc / VirtualFree flags and page protection (Win32 contract). */
#define WINCE_MEM_COMMIT 0x00001000u
#define WINCE_MEM_RESERVE 0x00002000u
#define WINCE_MEM_RELEASE 0x00008000u
#define WINCE_MEM_DECOMMIT 0x00004000u
#define WINCE_PAGE_NOACCESS 0x01u
#define WINCE_PAGE_READONLY 0x02u
#define WINCE_PAGE_READWRITE 0x04u
#define WINCE_PAGE_EXECUTE_READWRITE 0x40u

/* CreateFileW access / share / disposition (Win32 contract). */
#define WINCE_GENERIC_READ 0x80000000u
#define WINCE_GENERIC_WRITE 0x40000000u
#define WINCE_FILE_SHARE_READ 0x00000001u
#define WINCE_FILE_SHARE_WRITE 0x00000002u
/* Desktop Win32 FILE_SHARE_DELETE value.  Do NOT pass it to CE
 * CreateFileW: the CE share-mode contract has only READ and WRITE,
 * and this device rejects the DELETE bit outright -- every libc
 * open failed with it (QEMU artifact12/13: fopen of the result file
 * returned NULL, main exited at once, no RESULT-*.TXT, while the
 * share=0 startup marker and artifact11's share=READ|WRITE opens
 * worked).  The constant stays defined only so nobody re-adds it
 * thinking it was forgotten.  POSIX unlink/rename of an open file
 * is emulated in libc-min/src/file.c instead (rename-to-trash +
 * delete on last close; see design/posix.md). */
#define WINCE_FILE_SHARE_DELETE 0x00000004u
#define WINCE_FILE_SHARE_RW (WINCE_FILE_SHARE_READ | WINCE_FILE_SHARE_WRITE)
#define WINCE_CREATE_NEW 1u
#define WINCE_CREATE_ALWAYS 2u
#define WINCE_OPEN_EXISTING 3u
#define WINCE_OPEN_ALWAYS 4u
#define WINCE_TRUNCATE_EXISTING 5u
#define WINCE_FILE_ATTRIBUTE_NORMAL 0x00000080u
#define WINCE_FILE_ATTRIBUTE_READONLY 0x00000001u
#define WINCE_FILE_ATTRIBUTE_HIDDEN 0x00000002u
#define WINCE_FILE_ATTRIBUTE_SYSTEM 0x00000004u
#define WINCE_FILE_ATTRIBUTE_DIRECTORY 0x00000010u
#define WINCE_FILE_ATTRIBUTE_ARCHIVE 0x00000020u
#define WINCE_INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu

/* SetFilePointer move methods. */
#define WINCE_FILE_BEGIN 0u
#define WINCE_FILE_CURRENT 1u
#define WINCE_FILE_END 2u
#define WINCE_INVALID_SET_FILE_POINTER 0xFFFFFFFFu

/* GetLastError codes we translate (Win32 contract values). */
#define WINCE_ERROR_SUCCESS 0u
#define WINCE_ERROR_FILE_NOT_FOUND 2u
#define WINCE_ERROR_PATH_NOT_FOUND 3u
#define WINCE_ERROR_ACCESS_DENIED 5u
#define WINCE_ERROR_INVALID_HANDLE 6u
#define WINCE_ERROR_NOT_ENOUGH_MEMORY 8u
#define WINCE_ERROR_OUT_OF_MEMORY 14u
#define WINCE_ERROR_INVALID_PARAMETER 87u
#define WINCE_ERROR_ALREADY_EXISTS 183u
#define WINCE_ERROR_FILE_EXISTS 80u
#define WINCE_ERROR_HANDLE_EOF 38u
#define WINCE_ERROR_BROKEN_PIPE 109u
#define WINCE_ERROR_DISK_FULL 112u
#define WINCE_ERROR_NOT_SUPPORTED 50u
#define WINCE_ERROR_INVALID_NAME 123u
#define WINCE_ERROR_DIR_NOT_EMPTY 145u
#define WINCE_ERROR_NO_MORE_FILES 18u
#define WINCE_ERROR_SHARING_VIOLATION 32u
#define WINCE_ERROR_LOCK_VIOLATION 33u
#define WINCE_ERROR_WRITE_PROTECT 19u
#define WINCE_ERROR_NOT_READY 21u
#define WINCE_ERROR_BAD_PATHNAME 161u
#define WINCE_ERROR_FILENAME_EXCED_RANGE 206u
#define WINCE_ERROR_DIRECTORY 267u

/* CRITICAL_SECTION: opaque storage. The real layout is OS-private; we
 * only need enough suitably-aligned space. 64 bytes is deliberately
 * generous for ARM WinCE (desktop layout is 24 bytes on 32-bit) and must
 * be confirmed by on-device measurement before shrinking. */
typedef struct _WINCE_CRITICAL_SECTION {
  void *_opaque[16];
} WINCE_CRITICAL_SECTION;

#if defined(__WINCE__)
#define WINCE_API __declspec(dllimport)
#else
#define WINCE_API
#endif

/* The declarations below are a table: the trailing comment on each
 * line is the coredll/ws2 ordinal, aligned by hand for scanning.
 * Keep clang-format from re-aligning it block by block. */
// clang-format off
/* --- process / module / command line --- */
WINCE_API WCHAR *GetCommandLineW(void);                    /* @1231 */
WINCE_API DWORD GetModuleFileNameW(HMODULE module, WCHAR *buf,
                                   DWORD buf_chars);       /* @537  */
WINCE_API HMODULE GetModuleHandleW(const WCHAR *name);     /* @1177 */
WINCE_API BOOL TerminateProcess(HANDLE process, DWORD exit_code); /* @544 */
WINCE_API void ExitThread(DWORD exit_code);                /* @6    */
WINCE_API BOOL GetExitCodeProcess(HANDLE process, DWORD *code);   /* @519 */
WINCE_API void RaiseException(DWORD code, DWORD flags, DWORD nargs,
                              const uintptr_t *args);     /* @543  */
WINCE_API void Sleep(DWORD milliseconds);                  /* @496  */
WINCE_API DWORD GetTickCount(void);                        /* @535  */
/* Phase 3a time surface (libc-min/src/time.c).  FILETIME is 100ns
 * units since 1601-01-01 UTC; LARGE_INTEGER is a plain int64 here. */
typedef struct _WINCE_FILETIME {
  DWORD low;
  DWORD high;
} WINCE_FILETIME;
WINCE_API void GetSystemTimeAsFileTime(WINCE_FILETIME *ft); /* @2536 */
WINCE_API BOOL QueryPerformanceCounter(int64_t *count);     /* @538  */
WINCE_API BOOL QueryPerformanceFrequency(int64_t *freq);    /* @539  */
/* Device time zone (libc-min/src/time.c tzset fallback when TZ is
 * unset).  SYSTEMTIME / TIME_ZONE_INFORMATION use the standard Win32
 * contract layout (same basis as WIN32_FIND_DATAW below): Bias and
 * the Standard/Daylight biases are minutes added to local time to
 * get UTC; StandardDate/DaylightDate wDay is the occurrence within
 * the month (1..5, 5 = last), wMonth 0 means no DST.  The return
 * value is TIME_ZONE_ID_UNKNOWN/STANDARD/DAYLIGHT (0/1/2) or
 * 0xFFFFFFFF on failure.  Field layout is QEMU-unverified. */
typedef struct _WINCE_SYSTEMTIME {
  uint16_t year, month, day_of_week, day;
  uint16_t hour, minute, second, milliseconds;
} WINCE_SYSTEMTIME;
typedef struct _WINCE_TIME_ZONE_INFORMATION {
  int32_t bias;
  uint16_t standard_name[32];
  WINCE_SYSTEMTIME standard_date;
  int32_t standard_bias;
  uint16_t daylight_name[32];
  WINCE_SYSTEMTIME daylight_date;
  int32_t daylight_bias;
} WINCE_TIME_ZONE_INFORMATION;
WINCE_API DWORD GetTimeZoneInformation(
    WINCE_TIME_ZONE_INFORMATION *info); /* @27 */
WINCE_API void OutputDebugStringW(const WCHAR *str);      /* @541  */

/* --- errors --- */
WINCE_API DWORD GetLastError(void);                        /* @516 */
WINCE_API void SetLastError(DWORD code);                   /* @517 */

/* --- virtual memory / heap --- */
WINCE_API void *VirtualAlloc(void *addr, size_t size, DWORD alloc_type,
                             DWORD protect);               /* @524 */
WINCE_API BOOL VirtualFree(void *addr, size_t size, DWORD free_type); /* @525 */
WINCE_API BOOL VirtualProtect(void *addr, size_t size, DWORD new_protect,
                              DWORD *old_protect);         /* @526 */
/* MEMORY_BASIC_INFORMATION (Win32 contract layout).  The pthread
 * layer walks the allocation containing the current stack pointer
 * to learn the thread's stack extent for emutls registration
 * (design/pthread.md).  The layout is the long-standing Win32 one;
 * whether WinCE fills every field identically is unmeasured, so the
 * caller validates the result and falls back to a stack-size
 * estimate when it looks implausible. */
typedef struct _WINCE_MEMORY_BASIC_INFORMATION {
  void *base_address;
  void *allocation_base;
  DWORD allocation_protect;
  size_t region_size;
  DWORD state;
  DWORD protect;
  DWORD type;
} WINCE_MEMORY_BASIC_INFORMATION;
WINCE_API size_t VirtualQuery(const void *addr,
                              WINCE_MEMORY_BASIC_INFORMATION *info,
                              size_t info_size);           /* @527 */
WINCE_API HANDLE GetProcessHeap(void);                     /* @50  */
WINCE_API void *HeapAlloc(HANDLE heap, DWORD flags, size_t size);   /* @46 */
WINCE_API void *HeapReAlloc(HANDLE heap, DWORD flags, void *ptr,
                            size_t size);                  /* @47  */
WINCE_API BOOL HeapFree(HANDLE heap, DWORD flags, void *ptr);       /* @49 */
WINCE_API size_t HeapSize(HANDLE heap, DWORD flags, const void *ptr); /* @48 */

/* --- files --- */
WINCE_API HANDLE CreateFileW(const WCHAR *name, DWORD access, DWORD share,
                             void *security, DWORD disposition,
                             DWORD attrs, HANDLE template_file); /* @168 */
WINCE_API BOOL ReadFile(HANDLE file, void *buf, DWORD to_read,
                        DWORD *nread, void *overlapped);  /* @170 */
WINCE_API BOOL WriteFile(HANDLE file, const void *buf, DWORD to_write,
                         DWORD *nwritten, void *overlapped); /* @171 */
WINCE_API BOOL CloseHandle(HANDLE handle);                 /* @553 */
WINCE_API DWORD SetFilePointer(HANDLE file, int32_t distance_low,
                               int32_t *distance_high,
                               DWORD move_method);         /* @173 */
WINCE_API DWORD GetFileSize(HANDLE file, DWORD *size_high); /* @172 */
WINCE_API BOOL FlushFileBuffers(HANDLE file);              /* @175 */
WINCE_API BOOL DeleteFileW(const WCHAR *name);             /* @165 */
WINCE_API BOOL MoveFileW(const WCHAR *old_name, const WCHAR *new_name); /* @163 */
WINCE_API BOOL RemoveDirectoryW(const WCHAR *name);        /* @161 */
WINCE_API BOOL CreateDirectoryW(const WCHAR *name, void *security); /* @160 */
WINCE_API DWORD GetFileAttributesW(const WCHAR *name);     /* @166 */
/* WIN32_FIND_DATAW in the Windows CE layout (Phase 2c stat/dir),
 * which DIFFERS from desktop Win32: CE has a single dwOID where the
 * desktop has dwReserved0+dwReserved1, and no cAlternateFileName.
 * The desktop layout put file_name 4 bytes (2 UTF-16 units) too
 * late, so readdir returned names with their first two characters
 * cut off ("a.txt" -> "txt") while attribute-only users (stat of a
 * directory) worked -- QEMU posix-run9: stat ok, dir FAIL,
 * std::filesystem directory_iterator FAIL.  cFileName is MAX_PATH
 * (260) UTF-16 units; the whole struct is 560 bytes. */
typedef struct _WINCE_FIND_DATA {
  DWORD file_attributes;
  WINCE_FILETIME creation_time;
  WINCE_FILETIME last_access_time;
  WINCE_FILETIME last_write_time;
  DWORD file_size_high;
  DWORD file_size_low;
  DWORD oid;
  WCHAR file_name[260];
} WINCE_FIND_DATA;
#if defined(__cplusplus)
static_assert(sizeof(WINCE_FIND_DATA) == 560, "CE FIND_DATA size");
static_assert(__builtin_offsetof(WINCE_FIND_DATA, file_name) == 40,
              "CE FIND_DATA file_name offset");
#else
_Static_assert(sizeof(WINCE_FIND_DATA) == 560, "CE FIND_DATA size");
_Static_assert(__builtin_offsetof(WINCE_FIND_DATA, file_name) == 40,
               "CE FIND_DATA file_name offset");
#endif
typedef struct _WINCE_BY_HANDLE_FILE_INFORMATION {
  DWORD file_attributes;
  WINCE_FILETIME creation_time;
  WINCE_FILETIME last_access_time;
  WINCE_FILETIME last_write_time;
  DWORD volume_serial_number;
  DWORD file_size_high;
  DWORD file_size_low;
  DWORD number_of_links;
  DWORD file_index_high;
  DWORD file_index_low;
  DWORD oid; /* CE trailing word: the call writes 56 bytes total
                (measured on device, QEMU probe28 2026-12-13);
                the 52-byte desktop layout corrupts the stack. */
} WINCE_BY_HANDLE_FILE_INFORMATION;
#if defined(__cplusplus)
static_assert(sizeof(WINCE_BY_HANDLE_FILE_INFORMATION) == 56,
              "CE BY_HANDLE_FILE_INFORMATION size");
#else
_Static_assert(sizeof(WINCE_BY_HANDLE_FILE_INFORMATION) == 56,
               "CE BY_HANDLE_FILE_INFORMATION size");
#endif
WINCE_API HANDLE FindFirstFileW(const WCHAR *pattern,
                                WINCE_FIND_DATA *find_data); /* @167 */
WINCE_API BOOL FindNextFileW(HANDLE find, WINCE_FIND_DATA *find_data); /* @181 */
WINCE_API BOOL FindClose(HANDLE find);                     /* @180 */
WINCE_API BOOL SetFileAttributesW(const WCHAR *name, DWORD attrs); /* @169 */
WINCE_API BOOL GetFileInformationByHandle(
    HANDLE file, WINCE_BY_HANDLE_FILE_INFORMATION *info);  /* @174 */
WINCE_API BOOL GetFileTime(HANDLE file, WINCE_FILETIME *creation,
                           WINCE_FILETIME *last_access,
                           WINCE_FILETIME *last_write);    /* @176 */
WINCE_API BOOL SetFileTime(HANDLE file, const WINCE_FILETIME *creation,
                           const WINCE_FILETIME *last_access,
                           const WINCE_FILETIME *last_write); /* @177 */
WINCE_API BOOL SetEndOfFile(HANDLE file);                  /* @178 */
WINCE_API BOOL GetDiskFreeSpaceExW(const WCHAR *directory,
                                   uint64_t *free_available,
                                   uint64_t *total_bytes,
                                   uint64_t *total_free);  /* @184 */

/* --- synchronisation / threads --- */
WINCE_API void InitializeCriticalSection(WINCE_CRITICAL_SECTION *cs); /* @2 */
WINCE_API void DeleteCriticalSection(WINCE_CRITICAL_SECTION *cs);     /* @3 */
WINCE_API void EnterCriticalSection(WINCE_CRITICAL_SECTION *cs);      /* @4 */
WINCE_API void LeaveCriticalSection(WINCE_CRITICAL_SECTION *cs);      /* @5 */
WINCE_API BOOL TryEnterCriticalSection(WINCE_CRITICAL_SECTION *cs);   /* @1233 */
WINCE_API int32_t InterlockedIncrement(volatile int32_t *target);     /* @10 */
WINCE_API int32_t InterlockedDecrement(volatile int32_t *target);     /* @11 */
WINCE_API int32_t InterlockedExchange(volatile int32_t *target,
                                      int32_t value);      /* @12  */
WINCE_API int32_t InterlockedCompareExchange(volatile int32_t *target,
                                             int32_t exchange,
                                             int32_t comparand); /* @1492 */
WINCE_API HANDLE CreateThread(void *security, size_t stack_size,
                              DWORD (*start)(void *), void *param,
                              DWORD flags, DWORD *thread_id); /* @492 */
WINCE_API DWORD WaitForSingleObject(HANDLE handle, DWORD timeout_ms); /* @497 */
WINCE_API HANDLE CreateEventW(void *security, BOOL manual_reset,
                              BOOL initial_state, const WCHAR *name); /* @495 */
WINCE_API BOOL EventModify(HANDLE event, DWORD action);    /* @494 */
/* EventModify actions (WinCE contract): 1=reset, 2=pulse, 3=set.
 * There is no SetEvent/ResetEvent export on this device. */
#define WINCE_EVENT_RESET 1u
#define WINCE_EVENT_PULSE 2u
#define WINCE_EVENT_SET 3u
WINCE_API HANDLE CreateSemaphoreW(void *security, int32_t initial,
                                  int32_t maximum, const WCHAR *name); /* @1238 */
WINCE_API BOOL ReleaseSemaphore(HANDLE sem, int32_t release_count,
                                int32_t *previous);        /* @1239 */

/* TLS: only get/set exist; there is no TlsAlloc/TlsFree. How slot
 * indices are obtained on this device is unmeasured, so crt/libc-min
 * code does not use these yet (see crt/README.md). Declared for the
 * future emutls/pthread work. */
WINCE_API void *TlsGetValue(DWORD index);                  /* @15 */
WINCE_API BOOL TlsSetValue(DWORD index, void *value);      /* @16 */

/* --- dynamic loading (for later dlopen; ordinal via MAKEINTRESOURCE) --- */
WINCE_API HMODULE LoadLibraryW(const WCHAR *name);         /* @528 */
WINCE_API BOOL FreeLibrary(HMODULE module);                /* @529 */
WINCE_API void *GetProcAddressW(HMODULE module, const WCHAR *name); /* @530 */
WINCE_API void *GetProcAddressA(HMODULE module, const char *name);  /* @1230 */

/* --- ws2.dll sockets (Phase 2c socket layer, libc-min/src/socket.c) ---
 *
 * ws2.dll exports 82 entry points (verified 2026-12-12 against the
 * device-generated ws2.def, read-only reference; ordinal numbers
 * only).  Only the subset socket.c calls is declared here, under
 * __wince_ws2_* names: the POSIX names (socket, bind, select, ...)
 * are defined by socket.c itself, so the device entry points must
 * not share them.  That renaming is free because ws2.def imports by
 * ordinal NONAME -- the name in the .def is purely the local symbol
 * (verified locally: llvm-dlltool + lld-link produce a PE importing
 * ws2.dll by ordinal 48/82 for __wince_ws2_bind/__wince_ws2_socket).
 *
 * Notably ABSENT from ws2.dll: inet_pton, inet_ntop, poll,
 * gai_strerror, WSADuplicateSocket.  socket.c implements those.
 * gethostbyname @54 / getservbyname @60 exist but are not imported:
 * socket.c synthesises hostent/servent over getaddrinfo instead of
 * relying on device-owned struct layouts.
 *
 * Signatures follow the long-standing Winsock contract with plain C
 * types.  SOCKET is pointer-sized; INVALID_SOCKET is all-ones,
 * SOCKET_ERROR is -1, errors come from WSAGetLastError. */
typedef uint32_t WINCE_SOCKET; /* pointer-sized on the 32-bit target */
#define WINCE_INVALID_SOCKET ((WINCE_SOCKET)~(uint32_t)0)
#define WINCE_SOCKET_ERROR (-1)
/* WSADATA: opaque.  The desktop layout is ~400 bytes; the CE layout
 * is unmeasured, so reserve a generous 1024 bytes and never read
 * fields back (only WSAStartup's return code matters here). */
typedef struct _WINCE_WSADATA {
  unsigned char _opaque[1024];
} WINCE_WSADATA;
/* Winsock fd_set: count + array of SOCKETs (NOT the POSIX bitmask;
 * socket.c translates).  FD_SETSIZE on the device is taken as 64,
 * matching the fd table size. */
#define WINCE_FD_SETSIZE 64
typedef struct _WINCE_FD_SET {
  unsigned int fd_count;
  WINCE_SOCKET fd_array[WINCE_FD_SETSIZE];
} WINCE_FD_SET;
/* Device addrinfo (ADDRINFOA layout): ai_canonname comes BEFORE
 * ai_addr, unlike the POSIX struct in <netdb.h>.  socket.c
 * translates into its own allocation; never expose this. */
typedef struct _WINCE_ADDRINFO {
  int ai_flags;
  int ai_family;
  int ai_socktype;
  int ai_protocol;
  size_t ai_addrlen;
  char *ai_canonname;
  void *ai_addr; /* struct sockaddr, device layout == ours */
  struct _WINCE_ADDRINFO *ai_next;
} WINCE_ADDRINFO;
/* ioctlsocket commands (Winsock contract values). */
#define WINCE_FIONBIO 0x8004667Eu
#define WINCE_FIONREAD 0x4004667Fu

WINCE_API int __wince_ws2_WSAStartup(WORD version, WINCE_WSADATA *data); /* ws2 @38 */
WINCE_API int __wince_ws2_WSACleanup(void);                              /* ws2 @8  */
WINCE_API int __wince_ws2_WSAGetLastError(void);                         /* ws2 @17 */
WINCE_API WINCE_SOCKET __wince_ws2_socket(int af, int type,
                                          int protocol);                 /* ws2 @82 */
WINCE_API int __wince_ws2_closesocket(WINCE_SOCKET s);                   /* ws2 @49 */
WINCE_API int __wince_ws2_bind(WINCE_SOCKET s, const void *addr,
                               int addrlen);                             /* ws2 @48 */
WINCE_API int __wince_ws2_listen(WINCE_SOCKET s, int backlog);           /* ws2 @71 */
WINCE_API WINCE_SOCKET __wince_ws2_accept(WINCE_SOCKET s, void *addr,
                                          int *addrlen);                 /* ws2 @47 */
WINCE_API int __wince_ws2_connect(WINCE_SOCKET s, const void *addr,
                                  int addrlen);                          /* ws2 @50 */
WINCE_API int __wince_ws2_send(WINCE_SOCKET s, const char *buf, int len,
                               int flags);                               /* ws2 @77 */
WINCE_API int __wince_ws2_recv(WINCE_SOCKET s, char *buf, int len,
                               int flags);                               /* ws2 @74 */
WINCE_API int __wince_ws2_sendto(WINCE_SOCKET s, const char *buf, int len,
                                 int flags, const void *addr,
                                 int addrlen);                           /* ws2 @78 */
WINCE_API int __wince_ws2_recvfrom(WINCE_SOCKET s, char *buf, int len,
                                   int flags, void *addr,
                                   int *addrlen);                        /* ws2 @75 */
WINCE_API int __wince_ws2_shutdown(WINCE_SOCKET s, int how);             /* ws2 @81 */
WINCE_API int __wince_ws2_setsockopt(WINCE_SOCKET s, int level, int optname,
                                     const char *optval, int optlen);    /* ws2 @80 */
WINCE_API int __wince_ws2_getsockopt(WINCE_SOCKET s, int level, int optname,
                                     char *optval, int *optlen);         /* ws2 @63 */
WINCE_API int __wince_ws2_getsockname(WINCE_SOCKET s, void *addr,
                                      int *addrlen);                     /* ws2 @62 */
WINCE_API int __wince_ws2_getpeername(WINCE_SOCKET s, void *addr,
                                      int *addrlen);                     /* ws2 @57 */
WINCE_API int __wince_ws2_select(int nfds, WINCE_FD_SET *readfds,
                                 WINCE_FD_SET *writefds,
                                 WINCE_FD_SET *exceptfds,
                                 const void *timeout); /* struct timeval */ /* ws2 @76 */
WINCE_API int __wince_ws2_ioctlsocket(WINCE_SOCKET s, long cmd,
                                      unsigned long *argp);              /* ws2 @70 */
WINCE_API int __wince_ws2_getaddrinfo(const char *node, const char *service,
                                      const WINCE_ADDRINFO *hints,
                                      WINCE_ADDRINFO **res);             /* ws2 @52 */
WINCE_API void __wince_ws2_freeaddrinfo(WINCE_ADDRINFO *res);            /* ws2 @51 */
WINCE_API int __wince_ws2_getnameinfo(const void *addr, int addrlen,
                                      char *host, int hostlen, char *serv,
                                      int servlen, int flags);           /* ws2 @56 */
WINCE_API int __wince_ws2_gethostname(char *name, int namelen);          /* ws2 @55 */

// clang-format on

#ifdef __cplusplus
}
#endif

#endif /* _WINCE_CRT_WINCE_API_H */
