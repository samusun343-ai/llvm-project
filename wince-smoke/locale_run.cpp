//===-- locale_run.cpp - locale/time-zone self-check --------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Built-in locales (C/en_US/ja_JP) + time zones (POSIX TZ strings,
// DST rules, tzfile, device zone) in libc-min src/locale.c and
// src/time.c, and libc++ std::locale on top.  See design/locale.md.
//
// Self-checks, verdict written to \Storage Card\RESULT-LOCALE.TXT:
//   * TZ=JST-9 localtime/mktime/strftime %Z/%z, tzname/timezone
//   * EST5EDT DST transitions, ambiguous/nonexistent mktime
//   * southern-hemisphere and Jn rules
//   * TZ unset: device zone (GetTimeZoneInformation) consistency
//   * tzfile: synthetic file by absolute path and by zone name
//     under \Storage Card\zoneinfo
//   * setlocale ja_JP/en_US/C switching, Japanese strftime names,
//     localeconv/nl_langinfo, unknown locale fails visibly
//   * newlocale/uselocale/strftime_l
//   * std::locale ja_JP/en_US/C facets, unknown name throws
//   * wide ctype (iswalpha/towlower)
//
// The last line is authoritative:
//   LOCALE DONE pass=<0|1> fail_mask=0x<hex>
// A missing file or missing DONE line is a failure (hang included).
//
//===----------------------------------------------------------------------===//

#include <cerrno>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <langinfo.h>
#include <locale>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>

static const char result_path[] = "\\Storage Card\\RESULT-LOCALE.TXT";

enum {
  CHK_JST = 1u << 0,
  CHK_DST = 1u << 1,
  CHK_RULES = 1u << 2,
  CHK_DEVICE_TZ = 1u << 3,
  CHK_TZFILE = 1u << 4,
  CHK_SETLOCALE = 1u << 5,
  CHK_LOCALECONV = 1u << 6,
  CHK_NEWLOCALE = 1u << 7,
  CHK_STD_LOCALE = 1u << 8,
  CHK_CTYPE = 1u << 9,
};

static FILE *out;
static unsigned fail_mask;

static void check(unsigned bit, const char *name, bool ok) {
  std::fprintf(out, "LOCALE %s %s errno=%d\n", name, ok ? "ok" : "FAIL",
               errno);
  std::fflush(out);
  if (!ok)
    fail_mask |= bit;
}

static std::time_t utc(int y, int mo, int d, int h, int mi, int s) {
  std::tm tmv{};
  tmv.tm_year = y - 1900;
  tmv.tm_mon = mo - 1;
  tmv.tm_mday = d;
  tmv.tm_hour = h;
  tmv.tm_min = mi;
  tmv.tm_sec = s;
  return timegm(&tmv);
}

static void set_tz(const char *tz) {
  if (tz)
    setenv("TZ", tz, 1);
  else
    unsetenv("TZ");
  tzset();
}

static bool check_jst() {
  set_tz("JST-9");
  std::time_t t = 0;
  std::tm tmv;
  if (!localtime_r(&t, &tmv))
    return false;
  bool ok = tmv.tm_hour == 9 && tmv.tm_mday == 1 && tmv.tm_isdst == 0 &&
            tmv.tm_gmtoff == 32400 && std::strcmp(tmv.tm_zone, "JST") == 0 &&
            timezone == -32400 && daylight == 0 &&
            std::strcmp(tzname[0], "JST") == 0;
  char buf[128];
  std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M %Z %z %:z", &tmv);
  ok = ok && std::strcmp(buf, "1970-01-01 09:00 JST +0900 +09:00") == 0;
  tmv.tm_isdst = -1;
  ok = ok && mktime(&tmv) == 0;
  std::fprintf(out, "LOCALE jst strftime=[%s]\n", buf);
  return ok;
}

static bool check_dst() {
  set_tz("EST5EDT,M3.2.0/2,M11.1.0/2");
  bool ok = timezone == 18000 && daylight == 1 &&
            std::strcmp(tzname[0], "EST") == 0 &&
            std::strcmp(tzname[1], "EDT") == 0;
  std::tm tmv;
  std::time_t t = utc(2026, 7, 1, 12, 0, 0);
  localtime_r(&t, &tmv);
  ok = ok && tmv.tm_hour == 8 && tmv.tm_isdst == 1 &&
       tmv.tm_gmtoff == -14400 && std::strcmp(tmv.tm_zone, "EDT") == 0;
  t = utc(2026, 1, 15, 12, 0, 0);
  localtime_r(&t, &tmv);
  ok = ok && tmv.tm_hour == 7 && tmv.tm_isdst == 0 &&
       std::strcmp(tmv.tm_zone, "EST") == 0;
  /* spring forward 2026-03-08 02:00 EST = 07:00 UTC */
  t = utc(2026, 3, 8, 6, 59, 59);
  localtime_r(&t, &tmv);
  ok = ok && tmv.tm_hour == 1 && tmv.tm_isdst == 0;
  t = utc(2026, 3, 8, 7, 0, 0);
  localtime_r(&t, &tmv);
  ok = ok && tmv.tm_hour == 3 && tmv.tm_isdst == 1;
  /* ambiguous 2026-11-01 01:30: hint decides, default DST */
  std::tm want{};
  want.tm_year = 126;
  want.tm_mon = 10;
  want.tm_mday = 1;
  want.tm_hour = 1;
  want.tm_min = 30;
  want.tm_isdst = -1;
  ok = ok && mktime(&want) == utc(2026, 11, 1, 5, 30, 0) &&
       want.tm_isdst == 1;
  want = std::tm{};
  want.tm_year = 126;
  want.tm_mon = 10;
  want.tm_mday = 1;
  want.tm_hour = 1;
  want.tm_min = 30;
  want.tm_isdst = 0;
  ok = ok && mktime(&want) == utc(2026, 11, 1, 6, 30, 0);
  /* nonexistent 2026-03-08 02:30 shifts forward to 03:30 EDT */
  want = std::tm{};
  want.tm_year = 126;
  want.tm_mon = 2;
  want.tm_mday = 8;
  want.tm_hour = 2;
  want.tm_min = 30;
  want.tm_isdst = -1;
  ok = ok && mktime(&want) == utc(2026, 3, 8, 7, 30, 0) &&
       want.tm_hour == 3 && want.tm_isdst == 1;
  return ok;
}

static bool check_rules() {
  std::tm tmv;
  set_tz("NZST-12NZDT,M9.5.0/2,M4.1.0/3"); /* southern hemisphere */
  std::time_t t = utc(2026, 1, 15, 0, 0, 0);
  localtime_r(&t, &tmv);
  bool ok = tmv.tm_isdst == 1 && tmv.tm_gmtoff == 13 * 3600 &&
            std::strcmp(tmv.tm_zone, "NZDT") == 0;
  t = utc(2026, 7, 15, 0, 0, 0);
  localtime_r(&t, &tmv);
  ok = ok && tmv.tm_isdst == 0 && tmv.tm_gmtoff == 12 * 3600;
  set_tz("CST6CDT,J96/2,J302/2"); /* Jn rules */
  t = utc(2026, 4, 6, 7, 59, 59);
  localtime_r(&t, &tmv);
  ok = ok && tmv.tm_isdst == 0;
  t = utc(2026, 4, 6, 8, 0, 0);
  localtime_r(&t, &tmv);
  ok = ok && tmv.tm_isdst == 1 && tmv.tm_hour == 3;
  return ok;
}

static bool check_device_tz() {
  /* TZ unset: device zone via GetTimeZoneInformation @27.  The
   * values are device data, so this checks consistency and records
   * them, not a specific offset. */
  set_tz(nullptr);
  std::time_t now = std::time(nullptr);
  std::tm tmv;
  if (!localtime_r(&now, &tmv))
    return false;
  std::fprintf(out,
               "LOCALE device-tz tzname=[%s/%s] timezone=%ld daylight=%d "
               "gmtoff=%ld isdst=%d zone=[%s]\n",
               tzname[0], tzname[1], timezone, daylight, tmv.tm_gmtoff,
               tmv.tm_isdst, tmv.tm_zone ? tmv.tm_zone : "(null)");
  bool ok = tzname[0][0] != 0 && tmv.tm_zone && tmv.tm_zone[0] != 0 &&
            tmv.tm_gmtoff >= -14 * 3600 && tmv.tm_gmtoff <= 14 * 3600 &&
            (tmv.tm_isdst == 0 ? tmv.tm_gmtoff == -timezone : daylight == 1);
  tmv.tm_isdst = -1;
  ok = ok && mktime(&tmv) == now;
  return ok;
}

/* Synthetic tzfile v2: one transition at t=1000000000 from LMT
 * (+8:00) to JST (+9:00), footer rule JST-9. */
static bool write_tzfile(const char *path) {
  unsigned char file[512];
  size_t n = 0;
  auto put32 = [&](unsigned v) {
    file[n++] = (unsigned char)(v >> 24);
    file[n++] = (unsigned char)(v >> 16);
    file[n++] = (unsigned char)(v >> 8);
    file[n++] = (unsigned char)v;
  };
  for (int block = 0; block < 2; block++) {
    std::memcpy(file + n, "TZif2", 5);
    n += 5;
    for (int i = 0; i < 15; i++)
      file[n++] = 0;
    put32(0); put32(0); put32(0); /* isut, isstd, leap */
    put32(1);                     /* timecnt */
    put32(2);                     /* typecnt */
    put32(8);                     /* charcnt */
    if (block == 0) {
      put32(1000000000u);
    } else {
      put32(0);
      put32(1000000000u);
    }
    file[n++] = 1; /* type index */
    put32(8 * 3600); file[n++] = 0; file[n++] = 0; /* LMT */
    put32(9 * 3600); file[n++] = 0; file[n++] = 4; /* JST */
    std::memcpy(file + n, "LMT\0JST\0", 8);
    n += 8;
  }
  std::memcpy(file + n, "\nJST-9\n", 7);
  n += 7;
  FILE *f = std::fopen(path, "wb");
  if (!f)
    return false;
  bool ok = std::fwrite(file, 1, n, f) == n;
  std::fclose(f);
  return ok;
}

static bool check_tzfile() {
  const char *abs_path = "/Storage Card/LOCALE-TZFILE";
  if (!write_tzfile(abs_path))
    return false;
  set_tz(abs_path);
  std::tm tmv;
  std::time_t t = 0; /* before first transition: LMT */
  localtime_r(&t, &tmv);
  bool ok = tmv.tm_gmtoff == 8 * 3600 &&
            std::strcmp(tmv.tm_zone, "LMT") == 0;
  t = 1000000000;
  localtime_r(&t, &tmv);
  ok = ok && tmv.tm_gmtoff == 9 * 3600 &&
       std::strcmp(tmv.tm_zone, "JST") == 0;
  t = utc(2040, 1, 1, 0, 0, 0); /* footer rule */
  localtime_r(&t, &tmv);
  ok = ok && tmv.tm_gmtoff == 9 * 3600 && tmv.tm_hour == 9 &&
       timezone == -9 * 3600;
  /* Zone-name lookup under \Storage Card\zoneinfo. */
  mkdir("/Storage Card/zoneinfo", 0755);
  if (write_tzfile("/Storage Card/zoneinfo/TestZone")) {
    set_tz("TestZone");
    t = 1000000000;
    localtime_r(&t, &tmv);
    ok = ok && tmv.tm_gmtoff == 9 * 3600 &&
         std::strcmp(tmv.tm_zone, "JST") == 0;
    unlink("/Storage Card/zoneinfo/TestZone");
  } else {
    ok = false;
  }
  unlink(abs_path);
  return ok;
}

static bool check_setlocale() {
  set_tz("JST-9");
  std::time_t t = utc(2026, 12, 12, 3, 4, 5); /* Sat 12:04 JST */
  std::tm tmv;
  localtime_r(&t, &tmv);
  char buf[256];
  bool ok = std::strcmp(setlocale(LC_ALL, "C"), "C") == 0;
  std::strftime(buf, sizeof buf, "%A %B %p", &tmv);
  ok = ok && std::strcmp(buf, "Saturday December PM") == 0;
  ok = ok && std::strcmp(setlocale(LC_ALL, "ja_JP.UTF-8"),
                         "ja_JP.UTF-8") == 0;
  std::strftime(buf, sizeof buf, "%Y年%m月%d日 %A %B %p", &tmv);
  std::fprintf(out, "LOCALE ja strftime=[%s]\n", buf);
  ok = ok && std::strcmp(buf, "2026年12月12日 土曜日 12月 午後") == 0;
  ok = ok && std::strcmp(setlocale(LC_ALL, "en_US.utf8"),
                         "en_US.UTF-8") == 0;
  std::strftime(buf, sizeof buf, "%A %B %p %x", &tmv);
  ok = ok && std::strcmp(buf, "Saturday December PM 12/12/2026") == 0;
  /* unknown locales fail visibly, locale unchanged */
  ok = ok && setlocale(LC_ALL, "xx_YY.UTF-8") == nullptr &&
       setlocale(LC_ALL, "ja_JP.eucjp") == nullptr &&
       std::strcmp(setlocale(LC_ALL, nullptr), "en_US.UTF-8") == 0;
  return ok;
}

static bool check_localeconv() {
  setlocale(LC_ALL, "ja_JP.UTF-8");
  std::lconv *lc = std::localeconv();
  bool ok = std::strcmp(lc->decimal_point, ".") == 0 &&
            std::strcmp(lc->thousands_sep, ",") == 0 &&
            lc->grouping[0] == 3 && lc->grouping[1] == 0 &&
            std::strcmp(lc->int_curr_symbol, "JPY ") == 0 &&
            lc->frac_digits == 0;
  ok = ok && std::strcmp(nl_langinfo(MON_1), "1月") == 0 &&
       std::strcmp(nl_langinfo(DAY_1), "日曜日") == 0 &&
       std::strcmp(nl_langinfo(CODESET), "UTF-8") == 0 &&
       std::strcmp(nl_langinfo(AM_STR), "午前") == 0;
  setlocale(LC_ALL, "en_US.UTF-8");
  lc = std::localeconv();
  ok = ok && std::strcmp(lc->currency_symbol, "$") == 0 &&
       std::strcmp(lc->int_curr_symbol, "USD ") == 0 &&
       lc->frac_digits == 2;
  setlocale(LC_ALL, "C");
  lc = std::localeconv();
  ok = ok && std::strcmp(lc->thousands_sep, "") == 0 &&
       lc->frac_digits == 127;
  return ok;
}

static bool check_newlocale() {
  setlocale(LC_ALL, "C");
  std::time_t t = utc(2026, 12, 12, 3, 4, 5);
  std::tm tmv;
  localtime_r(&t, &tmv);
  char buf[128];
  locale_t ja = newlocale(LC_ALL_MASK, "ja_JP.UTF-8", nullptr);
  if (!ja)
    return false;
  strftime_l(buf, sizeof buf, "%B %A", &tmv, ja);
  bool ok = std::strcmp(buf, "12月 土曜日") == 0;
  std::strftime(buf, sizeof buf, "%B", &tmv);
  ok = ok && std::strcmp(buf, "December") == 0; /* global still C */
  locale_t prev = uselocale(ja);
  ok = ok && prev == LC_GLOBAL_LOCALE;
  std::strftime(buf, sizeof buf, "%B", &tmv);
  ok = ok && std::strcmp(buf, "12月") == 0 &&
       std::strcmp(std::localeconv()->int_curr_symbol, "JPY ") == 0;
  ok = ok && uselocale(prev) == ja;
  ok = ok && newlocale(LC_ALL_MASK, "xx_YY", nullptr) == nullptr;
  freelocale(ja);
  return ok;
}

static bool check_std_locale() {
  setlocale(LC_ALL, "C");
  std::time_t t = utc(2026, 12, 12, 3, 4, 5);
  std::tm tmv;
  localtime_r(&t, &tmv);
  bool ok = true;
  try {
    std::locale ja("ja_JP.UTF-8");
    const std::numpunct<char> &np =
        std::use_facet<std::numpunct<char>>(ja);
    ok = ok && np.decimal_point() == '.' && np.thousands_sep() == ',' &&
         np.grouping() == std::string("\3", 1);
    const std::moneypunct<char> &mp =
        std::use_facet<std::moneypunct<char>>(ja);
    ok = ok && mp.curr_symbol() == "¥" && mp.frac_digits() == 0;
    std::ostringstream oss;
    const std::time_put<char> &tp =
        std::use_facet<std::time_put<char>>(ja);
    tp.put(oss, oss, ' ', &tmv, 'B');
    std::fprintf(out, "LOCALE std::locale ja month=[%s]\n",
                 oss.str().c_str());
    ok = ok && oss.str() == "12月";
    std::locale en("en_US.UTF-8");
    const std::moneypunct<char> &mp_en =
        std::use_facet<std::moneypunct<char>>(en);
    ok = ok && mp_en.curr_symbol() == "$" && mp_en.frac_digits() == 2;
    std::locale c("C");
    const std::numpunct<char> &np_c =
        std::use_facet<std::numpunct<char>>(c);
    ok = ok && np_c.decimal_point() == '.' && np_c.thousands_sep() == ',';
    /* iostream formatting under ja locale: decimal point stays '.',
     * grouping \3 inserts the thousands separator. */
    std::ostringstream num;
    num.imbue(ja);
    num << 1234.5;
    std::fprintf(out, "LOCALE std::locale ja num=[%s] en_curr=[%s] "
                      "c_sep=[%c]\n",
                 num.str().c_str(), mp_en.curr_symbol().c_str(),
                 np_c.thousands_sep());
    ok = ok && num.str() == "1,234.5";
  } catch (...) {
    ok = false;
  }
  bool threw = false;
  try {
    std::locale bad("xx_YY.UTF-8");
  } catch (const std::runtime_error &) {
    threw = true;
  }
  ok = ok && threw; /* must fail visibly, not silently format as C */
  return ok;
}

static bool check_ctype() {
  return iswalpha(0x3042) && iswalpha(0x6F22) && !iswalpha(0x3002) &&
         towlower(L'A') == L'a' && towupper(L'a') == L'A' &&
         iswspace(0x3000) && iswdigit(L'5');
}

int main() {
  out = std::fopen(result_path, "w");
  if (!out)
    return 1;
  check(CHK_JST, "jst", check_jst());
  check(CHK_DST, "dst", check_dst());
  check(CHK_RULES, "rules", check_rules());
  check(CHK_DEVICE_TZ, "device-tz", check_device_tz());
  check(CHK_TZFILE, "tzfile", check_tzfile());
  check(CHK_SETLOCALE, "setlocale", check_setlocale());
  check(CHK_LOCALECONV, "localeconv", check_localeconv());
  check(CHK_NEWLOCALE, "newlocale", check_newlocale());
  check(CHK_STD_LOCALE, "std-locale", check_std_locale());
  check(CHK_CTYPE, "ctype", check_ctype());
  std::fprintf(out, "LOCALE DONE pass=%d fail_mask=0x%x\n",
               fail_mask == 0 ? 1 : 0, fail_mask);
  std::fclose(out);
  return fail_mask == 0 ? 0 : 1;
}
