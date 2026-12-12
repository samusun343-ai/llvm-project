/*===-- locale.c - WinCE minimal libc locales ---------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Built-in locales, no database files: "C"/"POSIX", "en_US" and
 * "ja_JP", all UTF-8 (the internal encoding; wchar_t is UTF-16).
 * Names may carry a UTF-8 codeset suffix ("ja_JP.UTF-8", ".utf8");
 * any other name or codeset is rejected (setlocale/newlocale return
 * NULL) so callers fail visibly instead of silently formatting as C.
 * "" resolves through LC_ALL / LC_<category> / LANG, falling back to
 * "C" when the environment says nothing (WinCE has no environment
 * block; setenv is the only source).  A composite
 * "LC_CTYPE=...;LC_NUMERIC=..." name (what setlocale(LC_ALL, NULL)
 * returns when categories differ) is accepted back by setlocale.
 *
 * A locale_t is one data row per category.  LC_CTYPE classification
 * itself (src/ctype.c, src/wctype.c) is the same Unicode-range
 * approximation for every row -- in a UTF-8 world en_US and ja_JP do
 * not differ there -- and collation is code-point order for every
 * row (no UCA tailoring; documented, not silently claimed).
 * LC_MESSAGES is minimal: YESEXPR/NOEXPR only, no message catalogs.
 *
 * This is the surface libc++ localization is built on
 * (__locale_dir/support/wince.h): std::locale("ja_JP.UTF-8") reaches
 * newlocale, numpunct/moneypunct read localeconv under uselocale,
 * time_put/time_get go through strftime_l (src/time.c).
 *
 *===----------------------------------------------------------------------===*/
#include "libc_internal.h"

#include <errno.h>
#include <langinfo.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>

enum { LOC_C = 0, LOC_EN_US = 1, LOC_JA_JP = 2, LOC_COUNT = 3 };

static const char *const en_day[7] = {"Sunday",   "Monday", "Tuesday",
                                      "Wednesday", "Thursday", "Friday",
                                      "Saturday"};
static const char *const en_abday[7] = {"Sun", "Mon", "Tue", "Wed",
                                        "Thu", "Fri", "Sat"};
static const char *const en_mon[12] = {"January", "February", "March",
                                       "April",   "May",      "June",
                                       "July",    "August",   "September",
                                       "October", "November", "December"};
static const char *const en_abmon[12] = {"Jan", "Feb", "Mar", "Apr",
                                         "May", "Jun", "Jul", "Aug",
                                         "Sep", "Oct", "Nov", "Dec"};
/* ja_JP names are the conventional Japanese calendar names. */
static const char *const ja_day[7] = {"日曜日", "月曜日", "火曜日",
                                      "水曜日", "木曜日", "金曜日",
                                      "土曜日"};
static const char *const ja_abday[7] = {"日", "月", "火", "水",
                                        "木", "金", "土"};
static const char *const ja_mon[12] = {"1月", "2月", "3月",  "4月",
                                       "5月", "6月", "7月",  "8月",
                                       "9月", "10月", "11月", "12月"};

#define UNSPEC 127 /* lconv "not specified" value */
static const struct __wince_locale_data locale_data[LOC_COUNT] = {
    {/* C / POSIX */
     "C", ".", "", "", "", "", "", "", "", "", "",
     UNSPEC, UNSPEC, UNSPEC, UNSPEC, UNSPEC, UNSPEC, UNSPEC, UNSPEC,
     UNSPEC, UNSPEC, UNSPEC, UNSPEC, UNSPEC, UNSPEC,
     {en_day[0], en_day[1], en_day[2], en_day[3], en_day[4], en_day[5],
      en_day[6]},
     {en_abday[0], en_abday[1], en_abday[2], en_abday[3], en_abday[4],
      en_abday[5], en_abday[6]},
     {en_mon[0], en_mon[1], en_mon[2], en_mon[3], en_mon[4], en_mon[5],
      en_mon[6], en_mon[7], en_mon[8], en_mon[9], en_mon[10], en_mon[11]},
     {en_abmon[0], en_abmon[1], en_abmon[2], en_abmon[3], en_abmon[4],
      en_abmon[5], en_abmon[6], en_abmon[7], en_abmon[8], en_abmon[9],
      en_abmon[10], en_abmon[11]},
     "AM", "PM", "%a %b %e %H:%M:%S %Y", "%m/%d/%y", "%H:%M:%S",
     "%I:%M:%S %p", "^[yY]", "^[nN]", ""},
    {/* en_US.UTF-8 */
     "en_US.UTF-8", ".", ",", "\3", "USD ", "$", ".", ",", "\3", "", "-",
     2, 2, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 1,
     {en_day[0], en_day[1], en_day[2], en_day[3], en_day[4], en_day[5],
      en_day[6]},
     {en_abday[0], en_abday[1], en_abday[2], en_abday[3], en_abday[4],
      en_abday[5], en_abday[6]},
     {en_mon[0], en_mon[1], en_mon[2], en_mon[3], en_mon[4], en_mon[5],
      en_mon[6], en_mon[7], en_mon[8], en_mon[9], en_mon[10], en_mon[11]},
     {en_abmon[0], en_abmon[1], en_abmon[2], en_abmon[3], en_abmon[4],
      en_abmon[5], en_abmon[6], en_abmon[7], en_abmon[8], en_abmon[9],
      en_abmon[10], en_abmon[11]},
     "AM", "PM", "%a %d %b %Y %r %Z", "%m/%d/%Y", "%r", "%I:%M:%S %p",
     "^[yY]", "^[nN]", "-$"},
    {/* ja_JP.UTF-8 */
     "ja_JP.UTF-8", ".", ",", "\3", "JPY ", "¥", ".", ",", "\3", "", "-",
     0, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 1,
     {ja_day[0], ja_day[1], ja_day[2], ja_day[3], ja_day[4], ja_day[5],
      ja_day[6]},
     {ja_abday[0], ja_abday[1], ja_abday[2], ja_abday[3], ja_abday[4],
      ja_abday[5], ja_abday[6]},
     {ja_mon[0], ja_mon[1], ja_mon[2], ja_mon[3], ja_mon[4], ja_mon[5],
      ja_mon[6], ja_mon[7], ja_mon[8], ja_mon[9], ja_mon[10], ja_mon[11]},
     {ja_mon[0], ja_mon[1], ja_mon[2], ja_mon[3], ja_mon[4], ja_mon[5],
      ja_mon[6], ja_mon[7], ja_mon[8], ja_mon[9], ja_mon[10], ja_mon[11]},
     "午前", "午後", "%Y年%m月%d日 %H時%M分%S秒", "%Y年%m月%d日",
     "%H時%M分%S秒", "%p%I時%M分%S秒", "^[yY]", "^[nN]", "-¥"},
};

struct __wince_locale {
  unsigned char cat[LC_MESSAGES + 1]; /* LOC_* per category; [LC_ALL] unused */
};
static struct __wince_locale global_locale; /* all LOC_C */
static _Thread_local locale_t thread_locale; /* NULL = global */

/* Parse one locale name (no "" handling): LOC_* or -1.  Accepts an
 * optional UTF-8 codeset suffix in any case, with or without '-'. */
static int parse_locale_name(const char *name) {
  if (!name)
    return -1;
  char base[16];
  size_t n = 0;
  while (name[n] && name[n] != '.' && name[n] != '@') {
    if (n + 1 >= sizeof base)
      return -1;
    base[n] = name[n];
    n++;
  }
  base[n] = 0;
  if (name[n] == '@')
    return -1; /* no modifiers */
  if (name[n] == '.') {
    /* codeset must be UTF-8: fold case, drop '-'. */
    char cs[8];
    size_t m = 0;
    for (const char *p = name + n + 1; *p; p++) {
      if (*p == '-')
        continue;
      if (m + 1 >= sizeof cs)
        return -1;
      char c = *p;
      if (c >= 'A' && c <= 'Z')
        c = (char)(c - 'A' + 'a');
      cs[m++] = c;
    }
    cs[m] = 0;
    if (strcmp(cs, "utf8") != 0)
      return -1;
  }
  if (strcmp(base, "C") == 0 || strcmp(base, "POSIX") == 0)
    return LOC_C;
  if (strcmp(base, "en_US") == 0)
    return LOC_EN_US;
  if (strcmp(base, "ja_JP") == 0)
    return LOC_JA_JP;
  return -1;
}

static const char *const category_names[LC_MESSAGES + 1] = {
    "LC_ALL",   "LC_COLLATE", "LC_CTYPE",   "LC_MONETARY",
    "LC_NUMERIC", "LC_TIME",  "LC_MESSAGES"};

/* Resolve "" for one category through the environment.  LOC_* or -1
 * when the environment names an unsupported locale (visible failure,
 * not a silent C). */
static int locale_from_env(int category) {
  const char *v = getenv("LC_ALL");
  if (!v || !*v)
    v = getenv(category_names[category]);
  if (!v || !*v)
    v = getenv("LANG");
  if (!v || !*v)
    return LOC_C;
  return parse_locale_name(v);
}

/* Resolve a setlocale/newlocale argument for one category. */
static int resolve_name(int category, const char *name) {
  if (name[0] == 0)
    return locale_from_env(category);
  return parse_locale_name(name);
}

static char composite_name[256];
static char *locale_name_of(const struct __wince_locale *loc, int category) {
  if (category != LC_ALL)
    return (char *)locale_data[loc->cat[category]].name;
  int first = loc->cat[LC_COLLATE];
  int uniform = 1;
  for (int c = LC_COLLATE; c <= LC_MESSAGES; c++)
    if (loc->cat[c] != first)
      uniform = 0;
  if (uniform)
    return (char *)locale_data[first].name;
  char *p = composite_name;
  char *end = composite_name + sizeof composite_name - 1;
  for (int c = LC_COLLATE; c <= LC_MESSAGES; c++) {
    const char *parts[3] = {category_names[c], "=",
                            locale_data[loc->cat[c]].name};
    if (c > LC_COLLATE && p < end)
      *p++ = ';';
    for (int i = 0; i < 3; i++)
      for (const char *s = parts[i]; *s && p < end; s++)
        *p++ = *s;
  }
  *p = 0;
  return composite_name;
}

char *setlocale(int category, const char *locale) {
  if (category < LC_ALL || category > LC_MESSAGES)
    return NULL;
  if (!locale)
    return locale_name_of(&global_locale, category); /* query */
  if (category != LC_ALL) {
    int id = resolve_name(category, locale);
    if (id < 0)
      return NULL;
    global_locale.cat[category] = (unsigned char)id;
    return locale_name_of(&global_locale, category);
  }
  /* LC_ALL: single name, "", or composite "LC_CTYPE=..;...". */
  if (!strchr(locale, '=')) {
    int ids[LC_MESSAGES + 1];
    for (int c = LC_COLLATE; c <= LC_MESSAGES; c++) {
      ids[c] = resolve_name(c, locale);
      if (ids[c] < 0)
        return NULL;
    }
    for (int c = LC_COLLATE; c <= LC_MESSAGES; c++)
      global_locale.cat[c] = (unsigned char)ids[c];
    return locale_name_of(&global_locale, LC_ALL);
  }
  struct __wince_locale next = global_locale;
  const char *p = locale;
  while (*p) {
    const char *eq = strchr(p, '=');
    if (!eq)
      return NULL;
    int cat = -1;
    for (int c = LC_COLLATE; c <= LC_MESSAGES; c++)
      if ((size_t)(eq - p) == strlen(category_names[c]) &&
          strncmp(p, category_names[c], (size_t)(eq - p)) == 0)
        cat = c;
    if (cat < 0)
      return NULL;
    char value[32];
    const char *semi = strchr(eq + 1, ';');
    size_t len = semi ? (size_t)(semi - (eq + 1)) : strlen(eq + 1);
    if (len >= sizeof value)
      return NULL;
    memcpy(value, eq + 1, len);
    value[len] = 0;
    int id = resolve_name(cat, value);
    if (id < 0)
      return NULL;
    next.cat[cat] = (unsigned char)id;
    p = semi ? semi + 1 : eq + 1 + len;
  }
  global_locale = next;
  return locale_name_of(&global_locale, LC_ALL);
}

const struct __wince_locale_data *__wince_locale_data_for(locale_t loc,
                                                          int category) {
  const struct __wince_locale *effective;
  if (loc == LC_GLOBAL_LOCALE)
    effective = &global_locale;
  else if (loc)
    effective = loc;
  else
    effective = thread_locale ? thread_locale : &global_locale;
  if (category < LC_COLLATE || category > LC_MESSAGES)
    category = LC_CTYPE;
  return &locale_data[effective->cat[category]];
}

struct lconv *localeconv(void) {
  /* Numeric fields from LC_NUMERIC, monetary from LC_MONETARY, of
   * the current (thread or global) locale. */
  const struct __wince_locale_data *num =
      __wince_locale_data_for(NULL, LC_NUMERIC);
  const struct __wince_locale_data *mon =
      __wince_locale_data_for(NULL, LC_MONETARY);
  static struct lconv conv;
  conv.decimal_point = (char *)num->decimal_point;
  conv.thousands_sep = (char *)num->thousands_sep;
  conv.grouping = (char *)num->grouping;
  conv.int_curr_symbol = (char *)mon->int_curr_symbol;
  conv.currency_symbol = (char *)mon->currency_symbol;
  conv.mon_decimal_point = (char *)mon->mon_decimal_point;
  conv.mon_thousands_sep = (char *)mon->mon_thousands_sep;
  conv.mon_grouping = (char *)mon->mon_grouping;
  conv.positive_sign = (char *)mon->positive_sign;
  conv.negative_sign = (char *)mon->negative_sign;
  conv.int_frac_digits = mon->int_frac_digits;
  conv.frac_digits = mon->frac_digits;
  conv.p_cs_precedes = mon->p_cs_precedes;
  conv.p_sep_by_space = mon->p_sep_by_space;
  conv.n_cs_precedes = mon->n_cs_precedes;
  conv.n_sep_by_space = mon->n_sep_by_space;
  conv.p_sign_posn = mon->p_sign_posn;
  conv.n_sign_posn = mon->n_sign_posn;
  conv.int_p_cs_precedes = mon->int_p_cs_precedes;
  conv.int_p_sep_by_space = mon->int_p_sep_by_space;
  conv.int_n_cs_precedes = mon->int_n_cs_precedes;
  conv.int_n_sep_by_space = mon->int_n_sep_by_space;
  conv.int_p_sign_posn = mon->int_p_sign_posn;
  conv.int_n_sign_posn = mon->int_n_sign_posn;
  return &conv;
}

/* --- POSIX locale objects --- */

locale_t newlocale(int category_mask, const char *locale, locale_t base) {
  if (!locale || (category_mask & ~LC_ALL_MASK) != 0) {
    errno = EINVAL;
    return NULL;
  }
  /* Categories outside the mask come from base, or C when base is
   * NULL; LC_GLOBAL_LOCALE as base means the global locale.  A base
   * that is reused is modified in place and returned (POSIX); on
   * failure it is left unchanged and not freed. */
  struct __wince_locale next;
  if (base == LC_GLOBAL_LOCALE)
    next = global_locale;
  else if (base)
    next = *base;
  else
    memset(&next, 0, sizeof next);
  for (int c = LC_COLLATE; c <= LC_MESSAGES; c++) {
    if (!(category_mask & (1 << c)))
      continue;
    int id = resolve_name(c, locale);
    if (id < 0) {
      errno = ENOENT;
      return NULL;
    }
    next.cat[c] = (unsigned char)id;
  }
  if (base && base != LC_GLOBAL_LOCALE) {
    *base = next;
    return base;
  }
  locale_t loc = malloc(sizeof *loc);
  if (!loc) {
    errno = ENOMEM;
    return NULL;
  }
  *loc = next;
  return loc;
}
locale_t duplocale(locale_t locale) {
  if (!locale) {
    errno = EINVAL;
    return NULL;
  }
  const struct __wince_locale *src =
      locale == LC_GLOBAL_LOCALE ? &global_locale : locale;
  locale_t copy = malloc(sizeof *copy);
  if (!copy) {
    errno = ENOMEM;
    return NULL;
  }
  *copy = *src;
  return copy;
}
void freelocale(locale_t locale) {
  if (locale && locale != LC_GLOBAL_LOCALE) {
    if (thread_locale == locale)
      thread_locale = NULL;
    free(locale);
  }
}
locale_t uselocale(locale_t locale) {
  locale_t previous = thread_locale ? thread_locale : LC_GLOBAL_LOCALE;
  if (locale == NULL)
    return previous; /* query */
  thread_locale = locale == LC_GLOBAL_LOCALE ? NULL : locale;
  return previous;
}

char *nl_langinfo_l(nl_item item, locale_t locale) {
  /* Time items follow LC_TIME, numeric LC_NUMERIC, the rest LC_CTYPE
   * / LC_MESSAGES as appropriate. */
  const struct __wince_locale_data *tim =
      __wince_locale_data_for(locale, LC_TIME);
  switch (item) {
  case CODESET: return (char *)"UTF-8";
  case D_T_FMT: return (char *)tim->d_t_fmt;
  case D_FMT: return (char *)tim->d_fmt;
  case T_FMT: return (char *)tim->t_fmt;
  case T_FMT_AMPM: return (char *)tim->t_fmt_ampm;
  case AM_STR: return (char *)tim->am_str;
  case PM_STR: return (char *)tim->pm_str;
  case RADIXCHAR:
    return (char *)__wince_locale_data_for(locale, LC_NUMERIC)
        ->decimal_point;
  case THOUSEP:
    return (char *)__wince_locale_data_for(locale, LC_NUMERIC)
        ->thousands_sep;
  case YESEXPR:
    return (char *)__wince_locale_data_for(locale, LC_MESSAGES)->yesexpr;
  case NOEXPR:
    return (char *)__wince_locale_data_for(locale, LC_MESSAGES)->noexpr;
  case CRNCYSTR:
    return (char *)__wince_locale_data_for(locale, LC_MONETARY)->crncystr;
  default:
    if (item >= DAY_1 && item <= DAY_7)
      return (char *)tim->day[item - DAY_1];
    if (item >= ABDAY_1 && item <= ABDAY_7)
      return (char *)tim->abday[item - ABDAY_1];
    if (item >= MON_1 && item <= MON_12)
      return (char *)tim->mon[item - MON_1];
    if (item >= ABMON_1 && item <= ABMON_12)
      return (char *)tim->abmon[item - ABMON_1];
    return (char *)"";
  }
}
char *nl_langinfo(nl_item item) { return nl_langinfo_l(item, NULL); }

/* *_l wrappers.  Every supported locale uses '.' as the decimal
 * point, so numeric parsing is locale-independent here; collation
 * is code-point order in every row (see header comment). */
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
/* strftime_l lives in src/time.c next to strftime. */
