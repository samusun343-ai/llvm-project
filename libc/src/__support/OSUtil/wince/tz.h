//===-- WinCE time zone engine backing ----------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L6 (design/libc-migration.md, design/locale.md): the time
// zone engine ported from libc-min/src/time.c.  Resolution order in
// tzset: TZ unset or ":" reads the device zone from
// GetTimeZoneInformation @27; TZ="" is UTC; a POSIX TZ string
// ("JST-9", "EST5EDT,M3.2.0/2,M11.1.0/2", Jn/n/Mm.w.d rules, s/z
// transition suffixes, southern hemisphere, <+0530> names) is parsed
// as rules; otherwise the value is a tzfile (TZif v1-v4, footer rule
// included) found by absolute path, or by zone name under TZDIR,
// \Storage Card\zoneinfo, \zoneinfo.  Anything unparseable is UTC
// (documented, not a silent error).  setenv("TZ", ...) followed by
// localtime re-reads TZ even without an explicit tzset (a superset
// of the POSIX requirement).
//
// tzname/timezone/daylight are published on every tzset, and the
// MSVC mirrors _tzname/_timezone/_daylight (stage L7) are kept in
// step through weak references when the program uses them.
// tm_zone points into storage that lives until the next tzset
// (the standard caveat).
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_TZ_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_TZ_H

#include "hdr/types/locale_t.h"
#include "hdr/types/size_t.h"
#include "hdr/types/struct_tm.h"
#include "hdr/types/time_t.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {

// Entrypoint backing (src/time/*.cpp, src/sys/times/wince/*.cpp).
void tzset_impl();
struct tm *localtime_r_impl(const time_t *timer, struct tm *result);
time_t mktime_impl(struct tm *tm);
time_t timegm_impl(struct tm *tm);
// strftime with LC_TIME names/formats from loc (nullptr = current
// thread/global locale) and %Z/%z from the tm itself.
size_t strftime_impl(char *buffer, size_t buffsz, const char *format,
                     const struct tm *timeptr, locale_t loc);
// Current zone offset/isdst at a UTC instant (gettimeofday's tz).
void tz_offset_now(long *off, int *isdst);

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_TZ_H
