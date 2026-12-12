/*===-- wctype.h - WinCE minimal libc (Phase 3a) ------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Wide classification for the C locale plus the Unicode ranges that
 * are unambiguous without a locale database: ASCII classes, and
 * iswalpha/iswprint covering non-ASCII letters by excluding the
 * known non-printing blocks (controls, surrogates, unassigned planes
 * are not modelled).  towlower/towupper handle ASCII and Latin-1.
 * Full Unicode tables arrive with a real locale/unicode phase; the
 * limits here are documented rather than hidden.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_WCTYPE_H
#define _WINCE_LIBCMIN_WCTYPE_H

#include <wchar.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned int wctype_t;
typedef unsigned int wctrans_t;

int iswalnum(wint_t c);
int iswalpha(wint_t c);
int iswblank(wint_t c);
int iswcntrl(wint_t c);
int iswdigit(wint_t c);
int iswgraph(wint_t c);
int iswlower(wint_t c);
int iswprint(wint_t c);
int iswpunct(wint_t c);
int iswspace(wint_t c);
int iswupper(wint_t c);
int iswxdigit(wint_t c);
int iswctype(wint_t c, wctype_t desc);
wctype_t wctype(const char *property);
wint_t towlower(wint_t c);
wint_t towupper(wint_t c);
wint_t towctrans(wint_t c, wctrans_t desc);
wctrans_t wctrans(const char *property);

typedef struct __wince_locale *locale_t;
int iswalnum_l(wint_t c, locale_t locale);
int iswalpha_l(wint_t c, locale_t locale);
int iswblank_l(wint_t c, locale_t locale);
int iswcntrl_l(wint_t c, locale_t locale);
int iswdigit_l(wint_t c, locale_t locale);
int iswgraph_l(wint_t c, locale_t locale);
int iswlower_l(wint_t c, locale_t locale);
int iswprint_l(wint_t c, locale_t locale);
int iswpunct_l(wint_t c, locale_t locale);
int iswspace_l(wint_t c, locale_t locale);
int iswupper_l(wint_t c, locale_t locale);
int iswxdigit_l(wint_t c, locale_t locale);
int iswctype_l(wint_t c, wctype_t desc, locale_t locale);
wctype_t wctype_l(const char *property, locale_t locale);
wint_t towlower_l(wint_t c, locale_t locale);
wint_t towupper_l(wint_t c, locale_t locale);
wint_t towctrans_l(wint_t c, wctrans_t desc, locale_t locale);
wctrans_t wctrans_l(const char *property, locale_t locale);

#ifdef __cplusplus
}
#endif
#endif
