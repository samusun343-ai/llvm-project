/*===-- wchar.h - WinCE minimal libc (Phase 1d-5) -----------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Minimal wide-character header: libc++'s <wchar.h> wrapper (pulled in
 * by libc++abi's demangler via <string_view>/<cwchar>) requires
 * mbstate_t and the wcschr-family declarations from the C library.
 * wchar_t is 2 bytes on WinCE (UTF-16).  Phase 3a completed the
 * surface: string/memory subset, UTF-8 multibyte conversion
 * (src/wchar.c) and wide stdio over the narrow FILE layer
 * (src/stdio.c).
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_WCHAR_H
#define _WINCE_LIBCMIN_WCHAR_H

#include <stddef.h>
#include <stdio.h> /* FILE: libc++ <cwchar> does using ::FILE */

/* Forward declaration for wcsftime; also makes libc++ <cwchar>'s
 * using ::tm resolve to the same entity as <ctime>'s. */
struct tm;

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned int wint_t;
typedef struct {
  unsigned int __state;
  wchar_t __wc;
} mbstate_t;

#define WEOF ((wint_t)-1)
#define WCHAR_MIN 0
#define WCHAR_MAX 0xffff

size_t wcslen(const wchar_t *s);
wchar_t *wcscpy(wchar_t *__restrict__ dest, const wchar_t *__restrict__ src);
wchar_t *wcsncpy(wchar_t *__restrict__ dest, const wchar_t *__restrict__ src,
                 size_t n);
wchar_t *wcscat(wchar_t *__restrict__ dest, const wchar_t *__restrict__ src);
wchar_t *wcsncat(wchar_t *__restrict__ dest, const wchar_t *__restrict__ src,
                 size_t n);
int wcscmp(const wchar_t *s1, const wchar_t *s2);
int wcsncmp(const wchar_t *s1, const wchar_t *s2, size_t n);
wchar_t *wcschr(const wchar_t *s, wchar_t c);
wchar_t *wcsrchr(const wchar_t *s, wchar_t c);
wchar_t *wcspbrk(const wchar_t *s1, const wchar_t *s2);
size_t wcsspn(const wchar_t *s1, const wchar_t *s2);
size_t wcscspn(const wchar_t *s1, const wchar_t *s2);
wchar_t *wcsstr(const wchar_t *s1, const wchar_t *s2);
wchar_t *wcstok(wchar_t *__restrict__ s1, const wchar_t *__restrict__ s2,
                wchar_t **__restrict__ ptr);

wchar_t *wmemchr(const wchar_t *s, wchar_t c, size_t n);
int wmemcmp(const wchar_t *s1, const wchar_t *s2, size_t n);
wchar_t *wmemcpy(wchar_t *__restrict__ dest, const wchar_t *__restrict__ src,
                 size_t n);
wchar_t *wmemmove(wchar_t *dest, const wchar_t *src, size_t n);
wchar_t *wmemset(wchar_t *s, wchar_t c, size_t n);

int mbsinit(const mbstate_t *ps);

/* Phase 3a: multibyte conversion.  The multibyte encoding is UTF-8
 * (the internal encoding everywhere in this libc); wchar_t is
 * UTF-16.  Invalid sequences fail with EILSEQ as C99 requires,
 * unlike the boundary converter in crt/utfconv.c which substitutes
 * U+FFFD for OS strings. */
#define MB_CUR_MAX 4
size_t mbrtowc(wchar_t *__restrict__ pwc, const char *__restrict__ s,
               size_t n, mbstate_t *__restrict__ ps);
size_t wcrtomb(char *__restrict__ s, wchar_t wc,
               mbstate_t *__restrict__ ps);
size_t mbrlen(const char *__restrict__ s, size_t n,
              mbstate_t *__restrict__ ps);
size_t mbsrtowcs(wchar_t *__restrict__ dst, const char **__restrict__ src,
                 size_t len, mbstate_t *__restrict__ ps);
size_t wcsrtombs(char *__restrict__ dst, const wchar_t **__restrict__ src,
                 size_t len, mbstate_t *__restrict__ ps);
size_t mbsnrtowcs(wchar_t *__restrict__ dst, const char **__restrict__ src,
                  size_t nms, size_t len, mbstate_t *__restrict__ ps);
size_t wcsnrtombs(char *__restrict__ dst, const wchar_t **__restrict__ src,
                  size_t nwc, size_t len, mbstate_t *__restrict__ ps);
size_t mbstowcs(wchar_t *__restrict__ dst, const char *__restrict__ src,
                size_t len);
size_t wcstombs(char *__restrict__ dst, const wchar_t *__restrict__ src,
                size_t len);
int mblen(const char *s, size_t n);
int mbtowc(wchar_t *__restrict__ pwc, const char *__restrict__ s, size_t n);
int wctomb(char *s, wchar_t wc);
wint_t btowc(int c);
int wctob(wint_t c);

size_t wcsftime(wchar_t *__restrict__ s, size_t maxsize,
                const wchar_t *__restrict__ format,
                const struct tm *__restrict__ tm);
int wcscoll(const wchar_t *s1, const wchar_t *s2);
typedef struct __wince_locale *locale_t;
int wcscoll_l(const wchar_t *s1, const wchar_t *s2, locale_t locale);
size_t wcsxfrm_l(wchar_t *__restrict__ dest, const wchar_t *__restrict__ src,
                 size_t n, locale_t locale);
size_t wcsxfrm(wchar_t *__restrict__ dest, const wchar_t *__restrict__ src,
               size_t n);
wchar_t *wcsdup(const wchar_t *s);

long wcstol(const wchar_t *__restrict__ str, wchar_t **__restrict__ endptr,
            int base);
unsigned long wcstoul(const wchar_t *__restrict__ str,
                      wchar_t **__restrict__ endptr, int base);
long long wcstoll(const wchar_t *__restrict__ str,
                  wchar_t **__restrict__ endptr, int base);
unsigned long long wcstoull(const wchar_t *__restrict__ str,
                            wchar_t **__restrict__ endptr, int base);
double wcstod(const wchar_t *__restrict__ str, wchar_t **__restrict__ endptr);
float wcstof(const wchar_t *__restrict__ str, wchar_t **__restrict__ endptr);
long double wcstold(const wchar_t *__restrict__ str,
                    wchar_t **__restrict__ endptr);

/* Wide stdio (Phase 3a): implemented over the narrow FILE layer by
 * UTF-8<->UTF-16 conversion in src/stdio.c.  Streams are not
 * orientation-locked: narrow and wide calls may be mixed, which is
 * more permissive than C99 but never less correct for programs that
 * follow the standard. */
int fwide(FILE *stream, int mode);
wint_t fgetwc(FILE *stream);
wint_t getwc(FILE *stream);
wint_t getwchar(void);
wchar_t *fgetws(wchar_t *__restrict__ s, int n, FILE *__restrict__ stream);
wint_t fputwc(wchar_t c, FILE *stream);
wint_t putwc(wchar_t c, FILE *stream);
wint_t putwchar(wchar_t c);
int fputws(const wchar_t *__restrict__ s, FILE *__restrict__ stream);
wint_t ungetwc(wint_t c, FILE *stream);
int fwprintf(FILE *__restrict__ stream, const wchar_t *__restrict__ format,
             ...);
int wprintf(const wchar_t *__restrict__ format, ...);
int swprintf(wchar_t *__restrict__ s, size_t n,
             const wchar_t *__restrict__ format, ...);
#include <stdarg.h>
int vfwprintf(FILE *__restrict__ stream, const wchar_t *__restrict__ format,
              va_list ap);
int vwprintf(const wchar_t *__restrict__ format, va_list ap);
int vswprintf(wchar_t *__restrict__ s, size_t n,
              const wchar_t *__restrict__ format, va_list ap);

/* MSVC CRT names (design/msvc.md).  ASCII case folding only. */
int _wcsicmp(const wchar_t *s1, const wchar_t *s2);
int _wcsnicmp(const wchar_t *s1, const wchar_t *s2, size_t n);
wchar_t *_wcsdup(const wchar_t *s);
wchar_t *_wcslwr(wchar_t *s);
wchar_t *_wcsupr(wchar_t *s);

#ifdef __cplusplus
}
#endif
#endif
