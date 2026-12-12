/*===-- ctype.h - WinCE minimal libc (Phase 1b) -------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * ASCII classification; the same for every built-in locale
 * (C/en_US/ja_JP, see locale.h).  Wide classification is in
 * wctype.h.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_CTYPE_H
#define _WINCE_LIBCMIN_CTYPE_H

#ifdef __cplusplus
extern "C" {
#endif

int isalpha(int c);
int isdigit(int c);
int isalnum(int c);
int isspace(int c);
int isupper(int c);
int islower(int c);
int isxdigit(int c);
int isprint(int c);
int ispunct(int c);
int iscntrl(int c);
int isgraph(int c);
int isblank(int c);
int toupper(int c);
int tolower(int c);

typedef struct __wince_locale *locale_t;
int isalpha_l(int c, locale_t locale);
int isdigit_l(int c, locale_t locale);
int isalnum_l(int c, locale_t locale);
int isspace_l(int c, locale_t locale);
int isupper_l(int c, locale_t locale);
int islower_l(int c, locale_t locale);
int isxdigit_l(int c, locale_t locale);
int isprint_l(int c, locale_t locale);
int ispunct_l(int c, locale_t locale);
int iscntrl_l(int c, locale_t locale);
int isgraph_l(int c, locale_t locale);
int isblank_l(int c, locale_t locale);
int toupper_l(int c, locale_t locale);
int tolower_l(int c, locale_t locale);

#ifdef __cplusplus
}
#endif
#endif
