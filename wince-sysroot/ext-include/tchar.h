/* tchar.h - TCHAR generic-text mappings.
 *
 * w32api itself never shipped tchar.h (that was the MinGW runtime),
 * so CeGCC-era code that includes <tchar.h> failed outright with
 * this toolchain.  This header (also shipped by the
 * samusun343-ai/w32api fork) supplies
 * the usual surface: _T/_TEXT, _TCHAR (when winnt.h has not
 * already defined it), the _tcs* string mappings, _tprintf family
 * and _tmain/_tWinMain entry-point names.
 *
 * Windows CE is Unicode-only, so with the windef.h defaults the
 * wide branch is the one that links; the narrow branch is kept so
 * the same source still syntax-checks for desktop targets.
 *
 * Not supplied: _tfopen/_topen in the wide branch.  There is no
 * _wfopen/_wopen in the WinCE sysroot to map to; code using them
 * needs a per-call port (fopen with a UTF-8 path, or CreateFileW).
 * _ttoi/_ttof map to wcstol/wcstod for the same reason.
 *
 * Part of the LLVM Project, under the Apache License v2.0 with
 * LLVM Exceptions.  See https://llvm.org/LICENSE.txt for license
 * information.  SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 */
#ifndef _TCHAR_H
#define _TCHAR_H
#if __GNUC__ >= 3
#pragma GCC system_header
#endif

#include <string.h>
#include <wchar.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <wctype.h>

#ifdef _UNICODE
#ifndef _TCHAR_DEFINED
#define _TCHAR_DEFINED
#ifndef _WINCE_LIBCMIN_WINDOWS_H
typedef wchar_t TCHAR;
#endif
typedef wchar_t _TCHAR;
#endif
#ifndef _T
#define _T(x) L##x
#endif
#ifndef _TEXT
#define _TEXT(x) L##x
#endif
#define _tmain wmain
#define _tWinMain WinMain
#define _tcscpy wcscpy
#define _tcsncpy wcsncpy
#define _tcscat wcscat
#define _tcsncat wcsncat
#define _tcslen wcslen
#define _tcscmp wcscmp
#define _tcsncmp wcsncmp
#define _tcschr wcschr
#define _tcsrchr wcsrchr
#define _tcsstr wcsstr
#define _tcstok wcstok
#define _tprintf wprintf
#define _stprintf swprintf
#define _sntprintf swprintf
#define _ftprintf fwprintf
#define _fgetts fgetws
#define _fputts fputws
#define _fgettc fgetwc
#define _fputtc fputwc
#define _gettc fgetwc
#define _puttc fputwc
#define _ttoi(x) ((int)wcstol((x), 0, 10))
#define _ttol(x) wcstol((x), 0, 10)
#define _ttof(x) wcstod((x), 0)
#define _tcstol wcstol
#define _tcstod wcstod
#define _istalpha iswalpha
#define _istdigit iswdigit
#define _istspace iswspace
#define _istalnum iswalnum
#define _totupper towupper
#define _totlower towlower
#else
#ifndef _TCHAR_DEFINED
#define _TCHAR_DEFINED
#ifndef _WINCE_LIBCMIN_WINDOWS_H
typedef char TCHAR;
#endif
typedef char _TCHAR;
#endif
#ifndef _T
#define _T(x) x
#endif
#ifndef _TEXT
#define _TEXT(x) x
#endif
#define _tmain main
#define _tWinMain WinMain
#define _tcscpy strcpy
#define _tcsncpy strncpy
#define _tcscat strcat
#define _tcsncat strncat
#define _tcslen strlen
#define _tcscmp strcmp
#define _tcsncmp strncmp
#define _tcschr strchr
#define _tcsrchr strrchr
#define _tcsstr strstr
#define _tcstok strtok
#define _tprintf printf
#define _stprintf sprintf
#define _sntprintf snprintf
#define _ftprintf fprintf
#define _fgetts fgets
#define _fputts fputs
#define _fgettc fgetc
#define _fputtc fputc
#define _gettc fgetc
#define _puttc fputc
#define _ttoi atoi
#define _ttol atol
#define _ttof atof
#define _tcstol strtol
#define _tcstod strtod
#define _istalpha isalpha
#define _istdigit isdigit
#define _istspace isspace
#define _istalnum isalnum
#define _totupper toupper
#define _totlower tolower
#define _tfopen fopen
#endif

#endif /* _TCHAR_H */
