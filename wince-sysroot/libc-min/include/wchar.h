/*===-- wchar.h - WinCE minimal libc (Phase 1d-5) -----------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Minimal wide-character header: libc++'s <wchar.h> wrapper (pulled in
 * by libc++abi's demangler via <string_view>/<cwchar>) requires
 * mbstate_t and the wcschr-family declarations from the C library.
 * wchar_t is 2 bytes on WinCE.  Only the string/memory subset is
 * implemented (src/wchar.c); wide stdio and conversion functions are
 * declared for header compatibility but not yet implemented -- do not
 * call them until they land.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_WCHAR_H
#define _WINCE_LIBCMIN_WCHAR_H

#include <stddef.h>
#include <stdio.h> /* FILE: libc++ <cwchar> does using ::FILE */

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

#ifdef __cplusplus
}
#endif
#endif
