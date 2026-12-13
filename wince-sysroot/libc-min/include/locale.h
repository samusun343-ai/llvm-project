/*===-- locale.h - WinCE minimal libc (Phase 3a) ------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Built-in locales, no database files: "C"/"POSIX", "en_US" and
 * "ja_JP", all UTF-8 (a ".UTF-8"/".utf8" suffix is accepted; any
 * other name or codeset is rejected with NULL so callers fail
 * visibly instead of silently formatting as C).  "" resolves
 * through LC_ALL / LC_<category> / LANG (setenv is the only source;
 * WinCE has no environment block), defaulting to "C".  coredll
 * exports no setlocale/localeconv (checked against the
 * device-generated def, read-only), so this is all in src/locale.c.
 * LC_CTYPE classification and collation (code-point order) are the
 * same for every built-in locale; LC_MESSAGES is YESEXPR/NOEXPR
 * only.  See design/locale.md.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_LOCALE_H
#define _WINCE_LIBCMIN_LOCALE_H

#ifdef __cplusplus
extern "C" {
#endif

#define LC_ALL 0
#define LC_COLLATE 1
#define LC_CTYPE 2
#define LC_MONETARY 3
#define LC_NUMERIC 4
#define LC_TIME 5
#define LC_MESSAGES 6

/* Layout must match LLVM libc's struct lconv
 * (libc/include/llvm-libc-types/struct_lconv.h): libc++ is built
 * against these headers but linked into LLVM-libc programs, so a
 * different field order makes moneypunct_byname<*, true> read
 * positive_sign out of the packed char fields and hang. */
struct lconv {
  char *decimal_point;
  char *thousands_sep;
  char *grouping;
  char *mon_decimal_point;
  char *mon_thousands_sep;
  char *mon_grouping;
  char *positive_sign;
  char *negative_sign;
  char *currency_symbol;
  char frac_digits;
  char p_cs_precedes;
  char n_cs_precedes;
  char p_sep_by_space;
  char n_sep_by_space;
  char p_sign_posn;
  char n_sign_posn;
  char *int_curr_symbol;
  char int_frac_digits;
  char int_p_cs_precedes;
  char int_n_cs_precedes;
  char int_p_sep_by_space;
  char int_n_sep_by_space;
  char int_p_sign_posn;
  char int_n_sign_posn;
};

char *setlocale(int category, const char *locale);
struct lconv *localeconv(void);

/* POSIX locale objects: one built-in locale row per category.
 * newlocale rejects unknown names with NULL/ENOENT instead of
 * silently substituting.  This is the surface libc++ localization
 * is built on. */
typedef struct __wince_locale *locale_t;
#define LC_COLLATE_MASK (1 << LC_COLLATE)
#define LC_CTYPE_MASK (1 << LC_CTYPE)
#define LC_MONETARY_MASK (1 << LC_MONETARY)
#define LC_NUMERIC_MASK (1 << LC_NUMERIC)
#define LC_TIME_MASK (1 << LC_TIME)
#define LC_MESSAGES_MASK (1 << LC_MESSAGES)
#define LC_ALL_MASK                                                            \
  (LC_COLLATE_MASK | LC_CTYPE_MASK | LC_MONETARY_MASK | LC_NUMERIC_MASK |     \
   LC_TIME_MASK | LC_MESSAGES_MASK)
#define LC_GLOBAL_LOCALE ((locale_t)-1)

locale_t newlocale(int category_mask, const char *locale, locale_t base);
locale_t duplocale(locale_t locale);
void freelocale(locale_t locale);
locale_t uselocale(locale_t locale);

#ifdef __cplusplus
}
#endif
#endif
