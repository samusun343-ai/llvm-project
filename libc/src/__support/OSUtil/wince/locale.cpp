//===-- WinCE locale implementation -------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Ported from libc-min/src/locale.c (design/locale.md); see locale.h
// for the contract.  Kept in its own object library (locale_impl) so
// programs that never touch locale do not pull the data tables in;
// the locale/langinfo/strftime entrypoints are the strong references.
//
//===----------------------------------------------------------------------===//

#include "src/__support/OSUtil/wince/locale.h"

#include "hdr/errno_macros.h"
#include "hdr/locale_macros.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/stdlib/environ_internal.h"
#include "src/string/memory_utils/inline_memcpy.h"

#include <stddef.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace {

enum { LOC_C = 0, LOC_EN_US = 1, LOC_JA_JP = 2, LOC_COUNT = 3 };

const char *const en_day[7] = {"Sunday",   "Monday", "Tuesday", "Wednesday",
                               "Thursday", "Friday", "Saturday"};
const char *const en_abday[7] = {"Sun", "Mon", "Tue", "Wed",
                                 "Thu", "Fri", "Sat"};
const char *const en_mon[12] = {"January", "February", "March",    "April",
                                "May",     "June",     "July",     "August",
                                "September", "October", "November", "December"};
const char *const en_abmon[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                  "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
// ja_JP names are the conventional Japanese calendar names.
const char *const ja_day[7] = {"日曜日", "月曜日", "火曜日", "水曜日",
                               "木曜日", "金曜日", "土曜日"};
const char *const ja_abday[7] = {"日", "月", "火", "水", "木", "金", "土"};
const char *const ja_mon[12] = {"1月", "2月", "3月",  "4月",  "5月",  "6月",
                                "7月", "8月", "9月",  "10月", "11月", "12月"};

constexpr char UNSPEC = 127; // lconv "not specified" value
const LocaleData locale_data[LOC_COUNT] = {
    {// C / POSIX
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
    {// en_US.UTF-8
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
    {// ja_JP.UTF-8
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

// A locale object is one row pointer per category, indexed
// [category - 1] (LC_COLLATE..LC_MESSAGES == 1..6 on WinCE).  The
// pointers are stored through struct __locale_t's data[] as the
// generic __locale_data type; only this file interprets them.
struct LocaleObject {
  const LocaleData *cat[6];
};

LocaleObject global_locale = {{&locale_data[LOC_C], &locale_data[LOC_C],
                               &locale_data[LOC_C], &locale_data[LOC_C],
                               &locale_data[LOC_C], &locale_data[LOC_C]}};
// nullptr = use the global locale.  emutls-backed, like errno.
thread_local locale_t thread_locale = nullptr;

locale_t as_locale_t(LocaleObject *obj) {
  return reinterpret_cast<locale_t>(obj);
}
LocaleObject *as_object(locale_t loc) {
  return reinterpret_cast<LocaleObject *>(loc);
}

bool str_eq(const char *a, const char *b) {
  while (*a && *a == *b) {
    ++a;
    ++b;
  }
  return *a == *b;
}
size_t str_len(const char *s) {
  size_t n = 0;
  while (s[n])
    ++n;
  return n;
}
const char *str_chr(const char *s, char c) {
  for (; *s; ++s)
    if (*s == c)
      return s;
  return nullptr;
}

// Parse one locale name (no "" handling): LOC_* or -1.  Accepts an
// optional UTF-8 codeset suffix in any case, with or without '-'.
int parse_locale_name(const char *name) {
  if (!name)
    return -1;
  char base[16];
  size_t n = 0;
  while (name[n] && name[n] != '.' && name[n] != '@') {
    if (n + 1 >= sizeof(base))
      return -1;
    base[n] = name[n];
    ++n;
  }
  base[n] = 0;
  if (name[n] == '@')
    return -1; // no modifiers
  if (name[n] == '.') {
    // codeset must be UTF-8: fold case, drop '-'.
    char cs[8];
    size_t m = 0;
    for (const char *p = name + n + 1; *p; ++p) {
      if (*p == '-')
        continue;
      if (m + 1 >= sizeof(cs))
        return -1;
      char c = *p;
      if (c >= 'A' && c <= 'Z')
        c = static_cast<char>(c - 'A' + 'a');
      cs[m++] = c;
    }
    cs[m] = 0;
    if (!str_eq(cs, "utf8"))
      return -1;
  }
  if (str_eq(base, "C") || str_eq(base, "POSIX"))
    return LOC_C;
  if (str_eq(base, "en_US"))
    return LOC_EN_US;
  if (str_eq(base, "ja_JP"))
    return LOC_JA_JP;
  return -1;
}

const char *const category_names[LC_MESSAGES + 1] = {
    "LC_ALL",   "LC_COLLATE", "LC_CTYPE",   "LC_MONETARY",
    "LC_NUMERIC", "LC_TIME",  "LC_MESSAGES"};

// Resolve "" for one category through the environment.  LOC_* or -1
// when the environment names an unsupported locale (visible failure,
// not a silent C).
int locale_from_env(int category) {
  auto &env = internal::EnvironmentManager::get_instance();
  const char *v = env.get("LC_ALL");
  if (!v || !*v)
    v = env.get(category_names[category]);
  if (!v || !*v)
    v = env.get("LANG");
  if (!v || !*v)
    return LOC_C;
  return parse_locale_name(v);
}

// Resolve a setlocale/newlocale argument for one category.
int resolve_name(int category, const char *name) {
  if (name[0] == 0)
    return locale_from_env(category);
  return parse_locale_name(name);
}

char composite_name[256];
char *locale_name_of(const LocaleObject *loc, int category) {
  if (category != LC_ALL)
    return const_cast<char *>(loc->cat[category - 1]->name);
  const LocaleData *first = loc->cat[LC_COLLATE - 1];
  bool uniform = true;
  for (int c = LC_COLLATE; c <= LC_MESSAGES; ++c)
    if (loc->cat[c - 1] != first)
      uniform = false;
  if (uniform)
    return const_cast<char *>(first->name);
  char *p = composite_name;
  char *end = composite_name + sizeof(composite_name) - 1;
  for (int c = LC_COLLATE; c <= LC_MESSAGES; ++c) {
    const char *parts[3] = {category_names[c], "=", loc->cat[c - 1]->name};
    if (c > LC_COLLATE && p < end)
      *p++ = ';';
    for (int i = 0; i < 3; ++i)
      for (const char *s = parts[i]; *s && p < end; ++s)
        *p++ = *s;
  }
  *p = 0;
  return composite_name;
}

} // namespace

const LocaleData *locale_data_for(locale_t loc, int category) {
  const LocaleObject *effective;
  if (loc == LC_GLOBAL_LOCALE)
    effective = &global_locale;
  else if (loc)
    effective = as_object(loc);
  else
    effective = thread_locale ? as_object(thread_locale) : &global_locale;
  if (category < LC_COLLATE || category > LC_MESSAGES)
    category = LC_CTYPE;
  return effective->cat[category - 1];
}

char *setlocale_impl(int category, const char *name) {
  if (category < LC_ALL || category > LC_MESSAGES)
    return nullptr;
  if (!name)
    return locale_name_of(&global_locale, category); // query
  if (category != LC_ALL) {
    int id = resolve_name(category, name);
    if (id < 0)
      return nullptr;
    global_locale.cat[category - 1] = &locale_data[id];
    return locale_name_of(&global_locale, category);
  }
  // LC_ALL: single name, "", or composite "LC_CTYPE=..;...".
  if (!str_chr(name, '=')) {
    int ids[LC_MESSAGES + 1];
    for (int c = LC_COLLATE; c <= LC_MESSAGES; ++c) {
      ids[c] = resolve_name(c, name);
      if (ids[c] < 0)
        return nullptr;
    }
    for (int c = LC_COLLATE; c <= LC_MESSAGES; ++c)
      global_locale.cat[c - 1] = &locale_data[ids[c]];
    return locale_name_of(&global_locale, LC_ALL);
  }
  LocaleObject next = global_locale;
  const char *p = name;
  while (*p) {
    const char *eq = str_chr(p, '=');
    if (!eq)
      return nullptr;
    int cat = -1;
    for (int c = LC_COLLATE; c <= LC_MESSAGES; ++c)
      if (static_cast<size_t>(eq - p) == str_len(category_names[c])) {
        bool same = true;
        for (size_t i = 0; i < static_cast<size_t>(eq - p); ++i)
          if (p[i] != category_names[c][i])
            same = false;
        if (same)
          cat = c;
      }
    if (cat < 0)
      return nullptr;
    char value[32];
    const char *semi = str_chr(eq + 1, ';');
    size_t len = semi ? static_cast<size_t>(semi - (eq + 1))
                      : str_len(eq + 1);
    if (len >= sizeof(value))
      return nullptr;
    inline_memcpy(value, eq + 1, len);
    value[len] = 0;
    int id = resolve_name(cat, value);
    if (id < 0)
      return nullptr;
    next.cat[cat - 1] = &locale_data[id];
    p = semi ? semi + 1 : eq + 1 + len;
  }
  global_locale = next;
  return locale_name_of(&global_locale, LC_ALL);
}

struct lconv *localeconv_impl() {
  // Numeric fields from LC_NUMERIC, monetary from LC_MONETARY, of
  // the current (thread or global) locale.
  const LocaleData *num = locale_data_for(nullptr, LC_NUMERIC);
  const LocaleData *mon = locale_data_for(nullptr, LC_MONETARY);
  static struct lconv conv;
  conv.decimal_point = const_cast<char *>(num->decimal_point);
  conv.thousands_sep = const_cast<char *>(num->thousands_sep);
  conv.grouping = const_cast<char *>(num->grouping);
  conv.mon_decimal_point = const_cast<char *>(mon->mon_decimal_point);
  conv.mon_thousands_sep = const_cast<char *>(mon->mon_thousands_sep);
  conv.mon_grouping = const_cast<char *>(mon->mon_grouping);
  conv.positive_sign = const_cast<char *>(mon->positive_sign);
  conv.negative_sign = const_cast<char *>(mon->negative_sign);
  conv.currency_symbol = const_cast<char *>(mon->currency_symbol);
  conv.frac_digits = mon->frac_digits;
  conv.p_cs_precedes = mon->p_cs_precedes;
  conv.n_cs_precedes = mon->n_cs_precedes;
  conv.p_sep_by_space = mon->p_sep_by_space;
  conv.n_sep_by_space = mon->n_sep_by_space;
  conv.p_sign_posn = mon->p_sign_posn;
  conv.n_sign_posn = mon->n_sign_posn;
  conv.int_curr_symbol = const_cast<char *>(mon->int_curr_symbol);
  conv.int_frac_digits = mon->int_frac_digits;
  conv.int_p_cs_precedes = mon->int_p_cs_precedes;
  conv.int_n_cs_precedes = mon->int_n_cs_precedes;
  conv.int_p_sep_by_space = mon->int_p_sep_by_space;
  conv.int_n_sep_by_space = mon->int_n_sep_by_space;
  conv.int_p_sign_posn = mon->int_p_sign_posn;
  conv.int_n_sign_posn = mon->int_n_sign_posn;
  return &conv;
}

locale_t newlocale_impl(int category_mask, const char *name, locale_t base) {
  if (!name || (category_mask & ~LC_ALL_MASK) != 0) {
    libc_errno = EINVAL;
    return nullptr;
  }
  // Categories outside the mask come from base, or C when base is
  // nullptr; LC_GLOBAL_LOCALE as base means the global locale.  A
  // base that is reused is modified in place and returned (POSIX);
  // on failure it is left unchanged and not freed.
  LocaleObject next;
  if (base == LC_GLOBAL_LOCALE)
    next = global_locale;
  else if (base)
    next = *as_object(base);
  else
    for (int i = 0; i < 6; ++i)
      next.cat[i] = &locale_data[LOC_C];
  for (int c = LC_COLLATE; c <= LC_MESSAGES; ++c) {
    if (!(category_mask & (1 << c)))
      continue;
    int id = resolve_name(c, name);
    if (id < 0) {
      libc_errno = ENOENT;
      return nullptr;
    }
    next.cat[c - 1] = &locale_data[id];
  }
  if (base && base != LC_GLOBAL_LOCALE) {
    *as_object(base) = next;
    return base;
  }
  auto *loc = static_cast<LocaleObject *>(heap_alloc(sizeof(LocaleObject)));
  if (!loc) {
    libc_errno = ENOMEM;
    return nullptr;
  }
  *loc = next;
  return as_locale_t(loc);
}

locale_t duplocale_impl(locale_t loc) {
  if (!loc) {
    libc_errno = EINVAL;
    return nullptr;
  }
  const LocaleObject *src =
      loc == LC_GLOBAL_LOCALE ? &global_locale : as_object(loc);
  auto *copy = static_cast<LocaleObject *>(heap_alloc(sizeof(LocaleObject)));
  if (!copy) {
    libc_errno = ENOMEM;
    return nullptr;
  }
  *copy = *src;
  return as_locale_t(copy);
}

void freelocale_impl(locale_t loc) {
  if (loc && loc != LC_GLOBAL_LOCALE) {
    if (thread_locale == loc)
      thread_locale = nullptr;
    heap_free(loc);
  }
}

locale_t uselocale_impl(locale_t loc) {
  locale_t previous = thread_locale ? thread_locale : LC_GLOBAL_LOCALE;
  if (loc == nullptr)
    return previous; // query
  thread_locale = loc == LC_GLOBAL_LOCALE ? nullptr : loc;
  return previous;
}

char *nl_langinfo_impl(int item, locale_t loc) {
  // Item numbers are the generated langinfo.h values (libc-min
  // numbering, preserved): CODESET=1, D_T_FMT=2, D_FMT=3, T_FMT=4,
  // T_FMT_AMPM=5, AM_STR=6, PM_STR=7, DAY_1..7=8..14,
  // ABDAY_1..7=15..21, MON_1..12=22..33, ABMON_1..12=34..45,
  // RADIXCHAR=46, THOUSEP=47, YESEXPR=48, NOEXPR=49, CRNCYSTR=50,
  // ERA..ALT_DIGITS=51..55 (no era data: empty string).
  // Time items follow LC_TIME, numeric LC_NUMERIC, the rest
  // LC_MESSAGES / LC_MONETARY as appropriate.
  const LocaleData *tim = locale_data_for(loc, LC_TIME);
  switch (item) {
  case 1: // CODESET
    return const_cast<char *>("UTF-8");
  case 2: // D_T_FMT
    return const_cast<char *>(tim->d_t_fmt);
  case 3: // D_FMT
    return const_cast<char *>(tim->d_fmt);
  case 4: // T_FMT
    return const_cast<char *>(tim->t_fmt);
  case 5: // T_FMT_AMPM
    return const_cast<char *>(tim->t_fmt_ampm);
  case 6: // AM_STR
    return const_cast<char *>(tim->am_str);
  case 7: // PM_STR
    return const_cast<char *>(tim->pm_str);
  case 46: // RADIXCHAR
    return const_cast<char *>(
        locale_data_for(loc, LC_NUMERIC)->decimal_point);
  case 47: // THOUSEP
    return const_cast<char *>(
        locale_data_for(loc, LC_NUMERIC)->thousands_sep);
  case 48: // YESEXPR
    return const_cast<char *>(locale_data_for(loc, LC_MESSAGES)->yesexpr);
  case 49: // NOEXPR
    return const_cast<char *>(locale_data_for(loc, LC_MESSAGES)->noexpr);
  case 50: // CRNCYSTR
    return const_cast<char *>(locale_data_for(loc, LC_MONETARY)->crncystr);
  default:
    if (item >= 8 && item <= 14) // DAY_1..DAY_7
      return const_cast<char *>(tim->day[item - 8]);
    if (item >= 15 && item <= 21) // ABDAY_1..ABDAY_7
      return const_cast<char *>(tim->abday[item - 15]);
    if (item >= 22 && item <= 33) // MON_1..MON_12
      return const_cast<char *>(tim->mon[item - 22]);
    if (item >= 34 && item <= 45) // ABMON_1..ABMON_12
      return const_cast<char *>(tim->abmon[item - 34]);
    return const_cast<char *>("");
  }
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
