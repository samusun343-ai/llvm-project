/*===-- locale.c - WinCE minimal libc (Phase 3a) ------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * C/POSIX locale only; see locale.h.
 *
 *===----------------------------------------------------------------------===*/
#include <locale.h>
#include <stddef.h>
#include <string.h>

static char c_name[] = "C";

char *setlocale(int category, const char *locale) {
  if (category < LC_ALL || category > LC_MESSAGES)
    return NULL;
  if (!locale)
    return c_name; /* query */
  if (locale[0] == 0 || strcmp(locale, "C") == 0 ||
      strcmp(locale, "POSIX") == 0)
    return c_name;
  return NULL; /* no other locale exists on the device */
}

struct lconv *localeconv(void) {
  static char empty[] = "";
  static char dot[] = ".";
  static struct lconv c_lconv;
  static int init;
  if (!init) {
    init = 1;
    c_lconv.decimal_point = dot;
    c_lconv.thousands_sep = empty;
    c_lconv.grouping = empty;
    c_lconv.int_curr_symbol = empty;
    c_lconv.currency_symbol = empty;
    c_lconv.mon_decimal_point = empty;
    c_lconv.mon_thousands_sep = empty;
    c_lconv.mon_grouping = empty;
    c_lconv.positive_sign = empty;
    c_lconv.negative_sign = empty;
    c_lconv.int_frac_digits = 127;
    c_lconv.frac_digits = 127;
    c_lconv.p_cs_precedes = 127;
    c_lconv.p_sep_by_space = 127;
    c_lconv.n_cs_precedes = 127;
    c_lconv.n_sep_by_space = 127;
    c_lconv.p_sign_posn = 127;
    c_lconv.n_sign_posn = 127;
    c_lconv.int_p_cs_precedes = 127;
    c_lconv.int_p_sep_by_space = 127;
    c_lconv.int_n_cs_precedes = 127;
    c_lconv.int_n_sep_by_space = 127;
    c_lconv.int_p_sign_posn = 127;
    c_lconv.int_n_sign_posn = 127;
  }
  return &c_lconv;
}

/* --- POSIX locale objects: C locale only --- */
#include <errno.h>
#include <langinfo.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>

struct __wince_locale {
  int is_c_locale;
};
static struct __wince_locale global_locale = {1};
static locale_t current_locale; /* NULL = global */

locale_t newlocale(int category_mask, const char *locale, locale_t base) {
  (void)category_mask;
  if (locale && locale[0] != 0 && strcmp(locale, "C") != 0 &&
      strcmp(locale, "POSIX") != 0) {
    errno = ENOENT;
    return NULL;
  }
  if (base && base != LC_GLOBAL_LOCALE)
    return base; /* reuse, per POSIX */
  locale_t loc = malloc(sizeof *loc);
  if (loc)
    loc->is_c_locale = 1;
  return loc;
}
locale_t duplocale(locale_t locale) {
  if (!locale || locale == LC_GLOBAL_LOCALE)
    locale = &global_locale;
  locale_t copy = malloc(sizeof *copy);
  if (copy)
    *copy = *locale;
  return copy;
}
void freelocale(locale_t locale) {
  if (locale && locale != LC_GLOBAL_LOCALE && locale != &global_locale) {
    if (current_locale == locale)
      current_locale = NULL;
    free(locale);
  }
}
locale_t uselocale(locale_t locale) {
  locale_t previous = current_locale ? current_locale : LC_GLOBAL_LOCALE;
  if (locale == NULL)
    return previous; /* query */
  current_locale = locale == LC_GLOBAL_LOCALE ? NULL : locale;
  return previous;
}

char *nl_langinfo_l(nl_item item, locale_t locale) {
  (void)locale;
  static const char *const days[] = {"Sunday",   "Monday", "Tuesday",
                                     "Wednesday", "Thursday", "Friday",
                                     "Saturday"};
  static const char *const abdays[] = {"Sun", "Mon", "Tue", "Wed",
                                       "Thu", "Fri", "Sat"};
  static const char *const mons[] = {"January", "February", "March",
                                     "April",   "May",      "June",
                                     "July",    "August",   "September",
                                     "October", "November", "December"};
  static const char *const abmons[] = {"Jan", "Feb", "Mar", "Apr",
                                       "May", "Jun", "Jul", "Aug",
                                       "Sep", "Oct", "Nov", "Dec"};
  switch (item) {
  case CODESET: return (char *)"UTF-8";
  case D_T_FMT: return (char *)"%a %b %e %H:%M:%S %Y";
  case D_FMT: return (char *)"%m/%d/%y";
  case T_FMT: return (char *)"%H:%M:%S";
  case T_FMT_AMPM: return (char *)"%I:%M:%S %p";
  case AM_STR: return (char *)"AM";
  case PM_STR: return (char *)"PM";
  case RADIXCHAR: return (char *)".";
  case THOUSEP: return (char *)"";
  case YESEXPR: return (char *)"^[yY]";
  case NOEXPR: return (char *)"^[nN]";
  case CRNCYSTR: return (char *)"";
  default:
    if (item >= DAY_1 && item <= DAY_7)
      return (char *)days[item - DAY_1];
    if (item >= ABDAY_1 && item <= ABDAY_7)
      return (char *)abdays[item - ABDAY_1];
    if (item >= MON_1 && item <= MON_12)
      return (char *)mons[item - MON_1];
    if (item >= ABMON_1 && item <= ABMON_12)
      return (char *)abmons[item - ABMON_1];
    return (char *)"";
  }
}
char *nl_langinfo(nl_item item) { return nl_langinfo_l(item, NULL); }

/* *_l wrappers: the locale argument is always the C locale. */
double strtod_l(const char *restrict str, char **restrict endptr,
                locale_t locale) {
  (void)locale;
  return strtod(str, endptr);
}
float strtof_l(const char *restrict str, char **restrict endptr,
               locale_t locale) {
  (void)locale;
  return strtof(str, endptr);
}
long double strtold_l(const char *restrict str, char **restrict endptr,
                      locale_t locale) {
  (void)locale;
  return strtold(str, endptr);
}
long strtol_l(const char *restrict str, char **restrict endptr, int base,
              locale_t locale) {
  (void)locale;
  return strtol(str, endptr, base);
}
unsigned long strtoul_l(const char *restrict str, char **restrict endptr,
                        int base, locale_t locale) {
  (void)locale;
  return strtoul(str, endptr, base);
}
long long strtoll_l(const char *restrict str, char **restrict endptr,
                    int base, locale_t locale) {
  (void)locale;
  return strtoll(str, endptr, base);
}
unsigned long long strtoull_l(const char *restrict str,
                              char **restrict endptr, int base,
                              locale_t locale) {
  (void)locale;
  return strtoull(str, endptr, base);
}
int strcoll_l(const char *s1, const char *s2, locale_t locale) {
  (void)locale;
  return strcoll(s1, s2);
}
size_t strxfrm_l(char *restrict dest, const char *restrict src, size_t n,
                 locale_t locale) {
  (void)locale;
  return strxfrm(dest, src, n);
}
int wcscoll_l(const wchar_t *s1, const wchar_t *s2, locale_t locale) {
  (void)locale;
  return wcscoll(s1, s2);
}
size_t wcsxfrm_l(wchar_t *restrict dest, const wchar_t *restrict src,
                 size_t n, locale_t locale) {
  (void)locale;
  return wcsxfrm(dest, src, n);
}
size_t strftime_l(char *restrict s, size_t maxsize,
                  const char *restrict format, const struct tm *restrict tm,
                  locale_t locale) {
  (void)locale;
  return strftime(s, maxsize, format, tm);
}
