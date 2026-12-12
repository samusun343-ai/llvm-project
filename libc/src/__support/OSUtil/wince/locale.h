//===-- WinCE locale data and locale-object backing --------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L6 (design/libc-migration.md, design/locale.md): the built-in
// locales ported from libc-min/src/locale.c.  No database files:
// "C"/"POSIX", "en_US" and "ja_JP", all UTF-8 (the internal encoding;
// wchar_t is UTF-16).  Names may carry a UTF-8 codeset suffix
// ("ja_JP.UTF-8", ".utf8"); any other name or codeset is rejected
// (setlocale/newlocale return nullptr) so callers fail visibly instead
// of silently formatting as C.  "" resolves through LC_ALL /
// LC_<category> / LANG, falling back to "C" when the environment says
// nothing (WinCE has no environment block; setenv is the only source).
// A composite "LC_CTYPE=...;LC_NUMERIC=..." name (what
// setlocale(LC_ALL, nullptr) returns when categories differ) is
// accepted back by setlocale.
//
// A locale_t is one data row per category: struct __locale_t's
// data[category - 1] (WinCE categories are 1..6, LC_ALL == 0) points
// at a LocaleData row below.  LC_CTYPE classification itself is the
// same Unicode-range approximation for every row -- in a UTF-8 world
// en_US and ja_JP do not differ there -- and collation is code-point
// order for every row (no UCA tailoring; documented, not silently
// claimed).  LC_MESSAGES is minimal: YESEXPR/NOEXPR only, no catalogs.
//
// This is the surface libc++ localization is built on
// (__locale_dir/support/wince.h): std::locale("ja_JP.UTF-8") reaches
// newlocale, numpunct/moneypunct read localeconv under uselocale,
// time_put/time_get go through strftime_l.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_LOCALE_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_LOCALE_H

#include "hdr/types/locale_t.h"
#include "include/llvm-libc-types/struct_lconv.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {

// One built-in locale row.  Field order is internal; localeconv()
// maps it onto struct lconv (whose generated layout differs from
// libc-min's, see design/libc-migration.md stage L6).
struct LocaleData {
  const char *name; // canonical: "C", "en_US.UTF-8", "ja_JP.UTF-8"
  const char *decimal_point;
  const char *thousands_sep;
  const char *grouping;
  const char *int_curr_symbol;
  const char *currency_symbol;
  const char *mon_decimal_point;
  const char *mon_thousands_sep;
  const char *mon_grouping;
  const char *positive_sign;
  const char *negative_sign;
  char int_frac_digits, frac_digits;
  char p_cs_precedes, p_sep_by_space, n_cs_precedes, n_sep_by_space;
  char p_sign_posn, n_sign_posn;
  char int_p_cs_precedes, int_p_sep_by_space;
  char int_n_cs_precedes, int_n_sep_by_space;
  char int_p_sign_posn, int_n_sign_posn;
  const char *day[7]; // Sunday first
  const char *abday[7];
  const char *mon[12];
  const char *abmon[12];
  const char *am_str, *pm_str;
  const char *d_t_fmt, *d_fmt, *t_fmt, *t_fmt_ampm;
  const char *yesexpr, *noexpr, *crncystr;
};

// Row for a category (LC_COLLATE..LC_MESSAGES).  loc nullptr means
// the calling thread's locale (uselocale) or the global one when no
// thread locale is set; LC_GLOBAL_LOCALE always means the global
// locale (setlocale).  Never returns nullptr.
const LocaleData *locale_data_for(locale_t loc, int category);

// Entrypoint backing (src/locale/*.cpp, src/langinfo/*.cpp).
char *setlocale_impl(int category, const char *name);
locale_t newlocale_impl(int category_mask, const char *name, locale_t base);
locale_t duplocale_impl(locale_t loc);
void freelocale_impl(locale_t loc);
locale_t uselocale_impl(locale_t loc);
struct lconv *localeconv_impl();
char *nl_langinfo_impl(int item, locale_t loc);

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_LOCALE_H
