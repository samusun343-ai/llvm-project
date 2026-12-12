/*===-- langinfo.h - WinCE minimal libc (Phase 3a) ----------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * langinfo for the built-in locales (src/locale.c): CODESET is
 * "UTF-8" (the internal encoding); day/month names and formats are
 * the LC_TIME row's, matching strftime in src/time.c.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_LANGINFO_H
#define _WINCE_LIBCMIN_LANGINFO_H

#ifdef __cplusplus
extern "C" {
#endif

typedef int nl_item;
#if defined(__has_include) && __has_include("llvm-libc-types/locale_t.h")
// LLVM libc sysroot: locale_t comes from the generated headers.
#include "llvm-libc-types/locale_t.h"
#else
typedef struct __wince_locale *locale_t;
#endif

enum {
  CODESET = 1,
  D_T_FMT,
  D_FMT,
  T_FMT,
  T_FMT_AMPM,
  AM_STR,
  PM_STR,
  DAY_1, DAY_2, DAY_3, DAY_4, DAY_5, DAY_6, DAY_7,
  ABDAY_1, ABDAY_2, ABDAY_3, ABDAY_4, ABDAY_5, ABDAY_6, ABDAY_7,
  MON_1, MON_2, MON_3, MON_4, MON_5, MON_6,
  MON_7, MON_8, MON_9, MON_10, MON_11, MON_12,
  ABMON_1, ABMON_2, ABMON_3, ABMON_4, ABMON_5, ABMON_6,
  ABMON_7, ABMON_8, ABMON_9, ABMON_10, ABMON_11, ABMON_12,
  RADIXCHAR,
  THOUSEP,
  YESEXPR,
  NOEXPR,
  CRNCYSTR,
  ERA,
  ERA_D_FMT,
  ERA_D_T_FMT,
  ERA_T_FMT,
  ALT_DIGITS
};

char *nl_langinfo(nl_item item);
char *nl_langinfo_l(nl_item item, locale_t locale);

#ifdef __cplusplus
}
#endif
#endif
