/*===-- libc_l6_llvm.c - LLVM libc stage L6 check -----------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===//
 *
 * Migration stage L6 self-check (design/libc-migration.md,
 * design/locale.md): built-in C/en_US/ja_JP locales (per-category,
 * composite setlocale round-trip, newlocale/duplocale/uselocale,
 * nl_langinfo(_l), *_l wide surface), the time zone engine
 * (POSIX TZ strings, DST rules, tzfile, device zone via
 * GetTimeZoneInformation @27, strftime %Z/%z/%G/%g/%V,
 * localtime/mktime/timegm/times), the math completion
 * (erf/erfc/lgamma/tgamma and the long double wrappers) and the
 * soft-float fenv.  Linked against LLVM libc + libm only
 * (build-libc-l6-llvm.sh); libc-min is not linked.
 *
 * The result file \Storage Card\RESULT-LIBC-L6-LLVM.TXT ends with
 *   LIBC-L6-LLVM DONE pass=<0|1> fail_mask=0x<hex>
 * written by the first-registered atexit handler.  Per-stage
 * marker lines carry rc/errno captured immediately after the
 * call they describe.
 *===----------------------------------------------------------------------===*/

#include <errno.h>
#include <fenv.h>
#include <langinfo.h>
#include <locale.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/times.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>

static const char result_path[] = "\\Storage Card\\RESULT-LIBC-L6-LLVM.TXT";

enum {
  CHK_JST = 1u << 0,
  CHK_DST = 1u << 1,
  CHK_RULES = 1u << 2,
  CHK_DEVICE_TZ = 1u << 3,
  CHK_TZFILE = 1u << 4,
  CHK_SETLOCALE = 1u << 5,
  CHK_LOCALECONV = 1u << 6,
  CHK_NEWLOCALE = 1u << 7,
  CHK_WIDE_L = 1u << 8,
  CHK_MATH = 1u << 9,
  CHK_FENV = 1u << 10,
  CHK_TIME_MISC = 1u << 11,
};

static FILE *out;
static unsigned fail_mask;

static void check(unsigned bit, const char *name, int ok) {
  fprintf(out, "LIBC-L6 %s %s errno=%d\n", name, ok ? "ok" : "FAIL", errno);
  fflush(out);
  if (!ok)
    fail_mask |= bit;
}

static time_t utc(int y, int mo, int d, int h, int mi, int s) {
  struct tm tmv;
  memset(&tmv, 0, sizeof tmv);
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

static int check_jst(void) {
  set_tz("JST-9");
  time_t t = 0;
  struct tm tmv;
  if (!localtime_r(&t, &tmv))
    return 0;
  int ok = tmv.tm_hour == 9 && tmv.tm_mday == 1 && tmv.tm_isdst == 0 &&
           tmv.tm_gmtoff == 32400 && strcmp(tmv.tm_zone, "JST") == 0 &&
           timezone == -32400 && daylight == 0 &&
           strcmp(tzname[0], "JST") == 0;
  char buf[128];
  strftime(buf, sizeof buf, "%Y-%m-%d %H:%M %Z %z %:z %::z", &tmv);
  ok = ok && strcmp(buf, "1970-01-01 09:00 JST +0900 +09:00 +09:00:00") == 0;
  fprintf(out, "LIBC-L6 jst strftime=[%s]\n", buf);
  tmv.tm_isdst = -1;
  ok = ok && mktime(&tmv) == 0;
  /* ISO week date: 2026-12-12 is Saturday of ISO week 50. */
  t = utc(2026, 12, 12, 3, 4, 5);
  localtime_r(&t, &tmv);
  strftime(buf, sizeof buf, "%G %g %V %u", &tmv);
  ok = ok && strcmp(buf, "2026 26 50 6") == 0;
  fprintf(out, "LIBC-L6 iso strftime=[%s]\n", buf);
  return ok;
}

static int check_dst(void) {
  set_tz("EST5EDT,M3.2.0/2,M11.1.0/2");
  int ok = timezone == 18000 && daylight == 1 &&
           strcmp(tzname[0], "EST") == 0 && strcmp(tzname[1], "EDT") == 0;
  struct tm tmv;
  time_t t = utc(2026, 7, 1, 12, 0, 0);
  localtime_r(&t, &tmv);
  ok = ok && tmv.tm_hour == 8 && tmv.tm_isdst == 1 &&
       tmv.tm_gmtoff == -14400 && strcmp(tmv.tm_zone, "EDT") == 0;
  t = utc(2026, 1, 15, 12, 0, 0);
  localtime_r(&t, &tmv);
  ok = ok && tmv.tm_hour == 7 && tmv.tm_isdst == 0 &&
       strcmp(tmv.tm_zone, "EST") == 0;
  /* spring forward 2026-03-08 02:00 EST = 07:00 UTC */
  t = utc(2026, 3, 8, 6, 59, 59);
  localtime_r(&t, &tmv);
  ok = ok && tmv.tm_hour == 1 && tmv.tm_isdst == 0;
  t = utc(2026, 3, 8, 7, 0, 0);
  localtime_r(&t, &tmv);
  ok = ok && tmv.tm_hour == 3 && tmv.tm_isdst == 1;
  /* ambiguous 2026-11-01 01:30: hint decides, default DST */
  struct tm want;
  memset(&want, 0, sizeof want);
  want.tm_year = 126;
  want.tm_mon = 10;
  want.tm_mday = 1;
  want.tm_hour = 1;
  want.tm_min = 30;
  want.tm_isdst = -1;
  ok = ok && mktime(&want) == utc(2026, 11, 1, 5, 30, 0) &&
       want.tm_isdst == 1;
  memset(&want, 0, sizeof want);
  want.tm_year = 126;
  want.tm_mon = 10;
  want.tm_mday = 1;
  want.tm_hour = 1;
  want.tm_min = 30;
  want.tm_isdst = 0;
  ok = ok && mktime(&want) == utc(2026, 11, 1, 6, 30, 0);
  /* nonexistent 2026-03-08 02:30 shifts forward to 03:30 EDT */
  memset(&want, 0, sizeof want);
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

static int check_rules(void) {
  struct tm tmv;
  set_tz("NZST-12NZDT,M9.5.0/2,M4.1.0/3"); /* southern hemisphere */
  time_t t = utc(2026, 1, 15, 0, 0, 0);
  localtime_r(&t, &tmv);
  int ok = tmv.tm_isdst == 1 && tmv.tm_gmtoff == 13 * 3600 &&
           strcmp(tmv.tm_zone, "NZDT") == 0;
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
  /* <+0530> name form, half-hour offset */
  set_tz("<+0530>-5:30");
  t = 0;
  localtime_r(&t, &tmv);
  ok = ok && tmv.tm_gmtoff == 19800 && tmv.tm_hour == 5 && tmv.tm_min == 30 &&
       strcmp(tmv.tm_zone, "+0530") == 0;
  return ok;
}

static int check_device_tz(void) {
  /* TZ unset: device zone via GetTimeZoneInformation @27.  The
   * values are device data, so this checks consistency and records
   * them, not a specific offset. */
  set_tz(NULL);
  time_t now = time(NULL);
  struct tm tmv;
  if (!localtime_r(&now, &tmv))
    return 0;
  fprintf(out,
          "LIBC-L6 device-tz tzname=[%s/%s] timezone=%ld daylight=%d "
          "gmtoff=%ld isdst=%d zone=[%s]\n",
          tzname[0], tzname[1], timezone, daylight, tmv.tm_gmtoff,
          tmv.tm_isdst, tmv.tm_zone ? tmv.tm_zone : "(null)");
  int ok = tzname[0][0] != 0 && tmv.tm_zone && tmv.tm_zone[0] != 0 &&
           tmv.tm_gmtoff >= -14 * 3600 && tmv.tm_gmtoff <= 14 * 3600 &&
           (tmv.tm_isdst == 0 ? tmv.tm_gmtoff == -timezone : daylight == 1);
  tmv.tm_isdst = -1;
  ok = ok && mktime(&tmv) == now;
  return ok;
}

/* Synthetic tzfile v2: one transition at t=1000000000 from LMT
 * (+8:00) to JST (+9:00), footer rule JST-9. */
static int write_tzfile(const char *path) {
  unsigned char file[512];
  size_t n = 0;
  for (int block = 0; block < 2; block++) {
    memcpy(file + n, "TZif2", 5);
    n += 5;
    for (int i = 0; i < 15; i++)
      file[n++] = 0;
    unsigned counts[6] = {0, 0, 0, 1, 2, 8};
    for (int i = 0; i < 6; i++) {
      unsigned v = counts[i];
      file[n++] = (unsigned char)(v >> 24);
      file[n++] = (unsigned char)(v >> 16);
      file[n++] = (unsigned char)(v >> 8);
      file[n++] = (unsigned char)v;
    }
    if (block == 1) {
      file[n++] = 0; file[n++] = 0; file[n++] = 0; file[n++] = 0;
    }
    unsigned trans = 1000000000u;
    file[n++] = (unsigned char)(trans >> 24);
    file[n++] = (unsigned char)(trans >> 16);
    file[n++] = (unsigned char)(trans >> 8);
    file[n++] = (unsigned char)trans;
    file[n++] = 1; /* type index */
    unsigned offs[2] = {8 * 3600, 9 * 3600};
    for (int i = 0; i < 2; i++) {
      file[n++] = (unsigned char)(offs[i] >> 24);
      file[n++] = (unsigned char)(offs[i] >> 16);
      file[n++] = (unsigned char)(offs[i] >> 8);
      file[n++] = (unsigned char)offs[i];
      file[n++] = 0;                    /* isdst */
      file[n++] = (unsigned char)(i * 4); /* abbr index */
    }
    memcpy(file + n, "LMT\0JST\0", 8);
    n += 8;
  }
  memcpy(file + n, "\nJST-9\n", 7);
  n += 7;
  FILE *f = fopen(path, "wb");
  if (!f)
    return 0;
  int ok = fwrite(file, 1, n, f) == n;
  fclose(f);
  return ok;
}

static int check_tzfile(void) {
  const char *abs_path = "/Storage Card/LOCALE-TZFILE";
  if (!write_tzfile(abs_path))
    return 0;
  set_tz(abs_path);
  struct tm tmv;
  time_t t = 0; /* before first transition: LMT */
  localtime_r(&t, &tmv);
  int ok = tmv.tm_gmtoff == 8 * 3600 && strcmp(tmv.tm_zone, "LMT") == 0;
  t = 1000000000;
  localtime_r(&t, &tmv);
  ok = ok && tmv.tm_gmtoff == 9 * 3600 && strcmp(tmv.tm_zone, "JST") == 0;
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
    ok = ok && tmv.tm_gmtoff == 9 * 3600 && strcmp(tmv.tm_zone, "JST") == 0;
    unlink("/Storage Card/zoneinfo/TestZone");
  } else {
    ok = 0;
  }
  unlink(abs_path);
  return ok;
}

static int check_setlocale(void) {
  set_tz("JST-9");
  time_t t = utc(2026, 12, 12, 3, 4, 5); /* Sat 12:04 JST */
  struct tm tmv;
  localtime_r(&t, &tmv);
  char buf[256];
  int ok = strcmp(setlocale(LC_ALL, "C"), "C") == 0;
  strftime(buf, sizeof buf, "%A %B %p", &tmv);
  ok = ok && strcmp(buf, "Saturday December PM") == 0;
  ok = ok && strcmp(setlocale(LC_ALL, "ja_JP.UTF-8"), "ja_JP.UTF-8") == 0;
  strftime(buf, sizeof buf, "%Y\xe5\xb9\xb4%m\xe6\x9c\x88%d\xe6\x97\xa5 %A %B %p", &tmv);
  fprintf(out, "LIBC-L6 ja strftime=[%s]\n", buf);
  ok = ok && strcmp(buf, "2026\xe5\xb9\xb4""12\xe6\x9c\x88""12\xe6\x97\xa5 "
                         "\xe5\x9c\x9f\xe6\x9b\x9c\xe6\x97\xa5 12\xe6\x9c\x88 "
                         "\xe5\x8d\x88\xe5\xbe\x8c") == 0;
  ok = ok && strcmp(setlocale(LC_ALL, "en_US.utf8"), "en_US.UTF-8") == 0;
  strftime(buf, sizeof buf, "%A %B %p %x", &tmv);
  ok = ok && strcmp(buf, "Saturday December PM 12/12/2026") == 0;
  /* unknown locales fail visibly, locale unchanged */
  ok = ok && setlocale(LC_ALL, "xx_YY.UTF-8") == NULL &&
       setlocale(LC_ALL, "ja_JP.eucjp") == NULL &&
       strcmp(setlocale(LC_ALL, NULL), "en_US.UTF-8") == 0;
  /* per-category + composite round-trip */
  ok = ok && strcmp(setlocale(LC_TIME, "ja_JP.UTF-8"), "ja_JP.UTF-8") == 0;
  const char *composite = setlocale(LC_ALL, NULL);
  fprintf(out, "LIBC-L6 composite=[%s]\n", composite);
  ok = ok && strstr(composite, "LC_TIME=ja_JP.UTF-8") != NULL &&
       strstr(composite, "LC_NUMERIC=en_US.UTF-8") != NULL;
  char saved[256];
  snprintf(saved, sizeof saved, "%s", composite);
  setlocale(LC_ALL, "C");
  ok = ok && setlocale(LC_ALL, saved) != NULL &&
       strcmp(setlocale(LC_TIME, NULL), "ja_JP.UTF-8") == 0 &&
       strcmp(setlocale(LC_NUMERIC, NULL), "en_US.UTF-8") == 0;
  /* "" resolves through the environment */
  setenv("LANG", "ja_JP.UTF-8", 1);
  ok = ok && strcmp(setlocale(LC_ALL, ""), "ja_JP.UTF-8") == 0;
  setenv("LC_ALL", "en_US.UTF-8", 1);
  ok = ok && strcmp(setlocale(LC_ALL, ""), "en_US.UTF-8") == 0;
  unsetenv("LC_ALL");
  unsetenv("LANG");
  setlocale(LC_ALL, "C");
  return ok;
}

static int check_localeconv(void) {
  setlocale(LC_ALL, "ja_JP.UTF-8");
  struct lconv *lc = localeconv();
  int ok = strcmp(lc->decimal_point, ".") == 0 &&
           strcmp(lc->thousands_sep, ",") == 0 && lc->grouping[0] == 3 &&
           lc->grouping[1] == 0 &&
           strcmp(lc->int_curr_symbol, "JPY ") == 0 && lc->frac_digits == 0;
  ok = ok && strcmp(nl_langinfo(MON_1), "1\xe6\x9c\x88") == 0 &&
       strcmp(nl_langinfo(DAY_1), "\xe6\x97\xa5\xe6\x9b\x9c\xe6\x97\xa5") == 0 &&
       strcmp(nl_langinfo(CODESET), "UTF-8") == 0 &&
       strcmp(nl_langinfo(AM_STR), "\xe5\x8d\x88\xe5\x89\x8d") == 0 &&
       strcmp(nl_langinfo(RADIXCHAR), ".") == 0;
  setlocale(LC_ALL, "en_US.UTF-8");
  lc = localeconv();
  ok = ok && strcmp(lc->currency_symbol, "$") == 0 &&
       strcmp(lc->int_curr_symbol, "USD ") == 0 && lc->frac_digits == 2 &&
       strcmp(nl_langinfo(D_FMT), "%m/%d/%Y") == 0;
  setlocale(LC_ALL, "C");
  lc = localeconv();
  ok = ok && strcmp(lc->thousands_sep, "") == 0 && lc->frac_digits == 127 &&
       strcmp(nl_langinfo(MON_1), "January") == 0;
  return ok;
}

static int check_newlocale(void) {
  setlocale(LC_ALL, "C");
  set_tz("JST-9");
  time_t t = utc(2026, 12, 12, 3, 4, 5);
  struct tm tmv;
  localtime_r(&t, &tmv);
  char buf[128];
  locale_t ja = newlocale(LC_ALL_MASK, "ja_JP.UTF-8", NULL);
  if (!ja)
    return 0;
  strftime_l(buf, sizeof buf, "%B %A", &tmv, ja);
  int ok = strcmp(buf, "12\xe6\x9c\x88 \xe5\x9c\x9f\xe6\x9b\x9c\xe6\x97\xa5") == 0;
  strftime(buf, sizeof buf, "%B", &tmv);
  ok = ok && strcmp(buf, "December") == 0; /* global still C */
  ok = ok && strcmp(nl_langinfo_l(MON_12, ja), "12\xe6\x9c\x88") == 0;
  locale_t prev = uselocale(ja);
  ok = ok && prev == LC_GLOBAL_LOCALE;
  strftime(buf, sizeof buf, "%B", &tmv);
  ok = ok && strcmp(buf, "12\xe6\x9c\x88") == 0 &&
       strcmp(localeconv()->int_curr_symbol, "JPY ") == 0;
  ok = ok && uselocale(prev) == ja;
  /* duplocale + base reuse */
  locale_t dup = duplocale(ja);
  ok = ok && dup != NULL && dup != ja;
  locale_t mixed = newlocale(LC_NUMERIC_MASK, "en_US.UTF-8", dup);
  ok = ok && mixed == dup;
  prev = uselocale(mixed);
  ok = ok && strcmp(localeconv()->int_curr_symbol, "JPY ") == 0 &&
       strcmp(localeconv()->thousands_sep, ",") == 0;
  uselocale(prev);
  freelocale(mixed);
  ok = ok && newlocale(LC_ALL_MASK, "xx_YY", NULL) == NULL;
  freelocale(ja);
  return ok;
}

static int check_wide_l(void) {
  locale_t ja = newlocale(LC_ALL_MASK, "ja_JP.UTF-8", NULL);
  if (!ja)
    return 0;
  int ok = iswalpha_l(0x3042, ja) && iswalpha_l(0x6F22, ja) &&
           !iswalpha_l(0x3002, ja) && iswspace_l(0x3000, ja) &&
           iswdigit_l(L'5', ja) && iswupper_l(L'A', ja) &&
           iswlower_l(L'a', ja) && iswalnum_l(L'5', ja) &&
           iswblank_l(L' ', ja) && iswcntrl_l(0x01, ja) &&
           iswgraph_l(L'x', ja) && iswprint_l(L'x', ja) &&
           iswpunct_l(L'!', ja) && iswxdigit_l(L'f', ja);
  ok = ok && towlower_l(L'A', ja) == L'a' && towupper_l(L'a', ja) == L'A';
  wctype_t alpha = wctype_l("alpha", ja);
  ok = ok && alpha != 0 && iswctype_l(0x3042, alpha, ja) &&
       wctype_l("bogus", ja) == 0;
  wctrans_t lower = wctrans_l("tolower", ja);
  wctrans_t upper = wctrans("toupper");
  ok = ok && lower != 0 && towctrans_l(L'A', lower, ja) == L'a' &&
       towctrans(L'a', upper) == L'A' && wctrans("bogus") == 0;
  /* collation is code-point order in every built-in locale */
  ok = ok && wcscoll_l(L"abc", L"abd", ja) < 0 &&
       wcscoll_l(L"abc", L"abc", ja) == 0;
  wchar_t xbuf[16];
  size_t n = wcsxfrm_l(xbuf, L"abc", 16, ja);
  ok = ok && n == 3 && wcscmp(xbuf, L"abc") == 0;
  freelocale(ja);
  return ok;
}

static int close_to(double got, double want, double tol) {
  double d = got - want;
  if (d < 0)
    d = -d;
  return d <= tol;
}

static int check_math(void) {
  int ok = close_to(erf(0.5), 0.5204998778130465, 1e-14) &&
           close_to(erf(1.0), 0.8427007929497149, 1e-14) &&
           close_to(erfc(1.0), 0.15729920705028513, 1e-14) &&
           close_to(erfc(3.0), 2.209049699858544e-5, 1e-17) &&
           erf(0.0) == 0.0 && erfc(0.0) == 1.0;
  ok = ok && close_to(erff(0.5f), 0.5204998778130465, 1e-6) &&
       close_to(erfcf(1.0f), 0.15729920705028513, 1e-6) &&
       close_to(erfl(0.5L), 0.5204998778130465, 1e-14) &&
       close_to(erfcl(1.0L), 0.15729920705028513, 1e-14);
  ok = ok && close_to(lgamma(5.0), 3.1780538303479458, 1e-12) &&
       close_to(lgamma(0.5), 0.5723649429247001, 1e-12) &&
       close_to(tgamma(5.0), 24.0, 1e-11) &&
       close_to(tgamma(0.5), 1.772453850905516, 1e-12) &&
       close_to(tgamma(-0.5), -3.544907701811032, 1e-11);
  ok = ok && close_to(lgammaf(5.0f), 3.1780538303479458, 1e-5) &&
       close_to(tgammaf(5.0f), 24.0, 1e-4) &&
       close_to(lgammal(5.0L), 3.1780538303479458, 1e-12) &&
       close_to(tgammal(5.0L), 24.0, 1e-11);
  errno = 0;
  double bad = tgamma(0.0);
  ok = ok && isnan(bad) && errno == EDOM;
  /* long double wrappers (long double == double here) */
  ok = ok && close_to(acosl(0.5L), 1.0471975511965976, 1e-14) &&
       close_to(sinl(1.0L), 0.8414709848078965, 1e-14) &&
       close_to(cosl(1.0L), 0.5403023058681397, 1e-14) &&
       close_to(expl(1.0L), 2.718281828459045, 1e-14) &&
       close_to(logl(10.0L), 2.302585092994046, 1e-14) &&
       close_to(powl(2.0L, 10.0L), 1024.0, 1e-11) &&
       close_to(hypotl(3.0L, 4.0L), 5.0, 1e-14) &&
       close_to(fmal(2.0L, 3.0L, 4.0L), 10.0, 1e-14) &&
       close_to(cbrtl(27.0L), 3.0, 1e-13) &&
       close_to(atanl(1.0L), 0.7853981633974483, 1e-14) &&
       close_to(sinhl(1.0L), 1.1752011936438014, 1e-14) &&
       close_to(tanhl(1.0L), 0.7615941559557649, 1e-14) &&
       close_to(exp2l(10.0L), 1024.0, 1e-11) &&
       close_to(log2l(1024.0L), 10.0, 1e-13) &&
       close_to(asinl(0.5L), 0.5235987755982989, 1e-14) &&
       close_to(tanl(1.0L), 1.5574077246549023, 1e-13);
  fprintf(out, "LIBC-L6 math erf(1)=%.17g lgamma(5)=%.17g tgamma(5)=%.17g\n",
          erf(1.0), lgamma(5.0), tgamma(5.0));
  return ok;
}

static int check_fenv(void) {
  /* Soft-float environment: round-to-nearest only; exception flags
   * are kept in software (thread-local) since there is no FPU. */
  int ok = fegetround() == FE_TONEAREST && fesetround(FE_TONEAREST) == 0 &&
           fesetround(FE_DOWNWARD) != 0 && fegetround() == FE_TONEAREST;
  ok = ok && feclearexcept(FE_ALL_EXCEPT) == 0 &&
       fetestexcept(FE_ALL_EXCEPT) == 0 && feraiseexcept(FE_INVALID) == 0 &&
       fetestexcept(FE_ALL_EXCEPT) == FE_INVALID &&
       feclearexcept(FE_ALL_EXCEPT) == 0 &&
       fetestexcept(FE_ALL_EXCEPT) == 0;
  fexcept_t flag = 0x1234;
  ok = ok && fegetexceptflag(&flag, FE_ALL_EXCEPT) == 0 && flag == 0 &&
       fesetexceptflag(&flag, FE_ALL_EXCEPT) == 0 &&
       feraiseexcept(FE_OVERFLOW) == 0 &&
       fegetexceptflag(&flag, FE_ALL_EXCEPT) == 0 &&
       (flag & FE_OVERFLOW) != 0 && feclearexcept(FE_ALL_EXCEPT) == 0 &&
       fesetexceptflag(&flag, FE_ALL_EXCEPT) == 0 &&
       fetestexcept(FE_ALL_EXCEPT) == (flag & FE_ALL_EXCEPT) &&
       feclearexcept(FE_ALL_EXCEPT) == 0;
  fenv_t env;
  ok = ok && fegetenv(&env) == 0 && fesetenv(&env) == 0 &&
       fesetenv(FE_DFL_ENV) == 0 && feholdexcept(&env) == 0 &&
       feupdateenv(&env) == 0 && fegetenv(NULL) != 0;
  return ok;
}

static int check_time_misc(void) {
  set_tz("JST-9");
  struct tm tmv;
  memset(&tmv, 0, sizeof tmv);
  tmv.tm_year = 126;
  tmv.tm_mon = 11;
  tmv.tm_mday = 12;
  tmv.tm_hour = 12;
  tmv.tm_min = 4;
  tmv.tm_sec = 5;
  int ok = timegm(&tmv) == utc(2026, 12, 12, 12, 4, 5) &&
           tmv.tm_wday == 6; /* normalised */
  struct tms tms1, tms2;
  clock_t c1 = times(&tms1);
  clock_t c2 = times(&tms2);
  ok = ok && c1 != (clock_t)-1 && c2 >= c1 && tms1.tms_stime == 0 &&
       tms1.tms_cutime == 0 && tms1.tms_cstime == 0 &&
       tms2.tms_utime >= tms1.tms_utime;
  struct timeval tv;
  /* gettimeofday's second argument is void * in the generated
   * header; the POSIX layout is written through it. */
  struct {
    int tz_minuteswest;
    int tz_dsttime;
  } zone;
  ok = ok && gettimeofday(&tv, &zone) == 0 && tv.tv_sec > 0 &&
       zone.tz_minuteswest == -540 && zone.tz_dsttime == 0;
  /* ctime is local time */
  time_t t = 0;
  char *cs = ctime(&t);
  ok = ok && cs != NULL && strstr(cs, "09:00:00") != NULL;
  fprintf(out, "LIBC-L6 ctime=[%s]", cs ? cs : "(null)\n");
  return ok;
}

static void finish(void) {
  fprintf(out, "LIBC-L6-LLVM DONE pass=%d fail_mask=0x%x\n",
          fail_mask == 0 ? 1 : 0, fail_mask);
  fclose(out);
}

int main(void) {
  out = fopen(result_path, "w");
  if (!out)
    return 1;
  atexit(finish);
  check(CHK_JST, "jst", check_jst());
  check(CHK_DST, "dst", check_dst());
  check(CHK_RULES, "rules", check_rules());
  check(CHK_DEVICE_TZ, "device-tz", check_device_tz());
  check(CHK_TZFILE, "tzfile", check_tzfile());
  check(CHK_SETLOCALE, "setlocale", check_setlocale());
  check(CHK_LOCALECONV, "localeconv", check_localeconv());
  check(CHK_NEWLOCALE, "newlocale", check_newlocale());
  check(CHK_WIDE_L, "wide-l", check_wide_l());
  check(CHK_MATH, "math", check_math());
  check(CHK_FENV, "fenv", check_fenv());
  check(CHK_TIME_MISC, "time-misc", check_time_misc());
  return fail_mask == 0 ? 0 : 1;
}
