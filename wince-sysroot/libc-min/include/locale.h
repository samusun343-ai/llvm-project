/*===-- locale.h - WinCE minimal libc (Phase 3a) ------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * C/POSIX locale only: coredll exports no setlocale/localeconv
 * (checked against the device-generated def, read-only) and there is
 * no locale database on the device.  setlocale() accepts "C", "POSIX"
 * and "" (which resolves to "C" -- there is no environment locale to
 * inherit) and rejects everything else with NULL, so callers that
 * require a real locale fail visibly instead of formatting wrongly.
 * The POSIX *_l / newlocale surface that libc++ localization needs
 * is a later phase (see design/libcxx.md); it is not declared here
 * until it is implemented.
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

struct lconv {
  char *decimal_point;
  char *thousands_sep;
  char *grouping;
  char *int_curr_symbol;
  char *currency_symbol;
  char *mon_decimal_point;
  char *mon_thousands_sep;
  char *mon_grouping;
  char *positive_sign;
  char *negative_sign;
  char int_frac_digits;
  char frac_digits;
  char p_cs_precedes;
  char p_sep_by_space;
  char n_cs_precedes;
  char n_sep_by_space;
  char p_sign_posn;
  char n_sign_posn;
  char int_p_cs_precedes;
  char int_p_sep_by_space;
  char int_n_cs_precedes;
  char int_n_sep_by_space;
  char int_p_sign_posn;
  char int_n_sign_posn;
};

char *setlocale(int category, const char *locale);
struct lconv *localeconv(void);

/* POSIX locale objects (Phase 3a): only the C/POSIX locale exists,
 * so every locale_t is that locale; newlocale rejects other names
 * with NULL/EINVAL instead of silently substituting.  This is the
 * surface libc++ localization is built on. */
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
