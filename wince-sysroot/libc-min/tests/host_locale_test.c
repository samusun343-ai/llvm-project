/* Host-only logic test (NOT built for WinCE): time zones (POSIX TZ
 * strings, DST rules incl. southern hemisphere and Jn, tzfile,
 * device-zone fallback) and built-in locales (C/en_US/ja_JP,
 * setlocale/newlocale/uselocale, localeconv, nl_langinfo,
 * strftime_l) with coredll entry points stubbed.
 * Run:
 *   clang -w -fno-builtin -nostdinc -I libc-min/tests/host_include \
 *     -I libc-min/include \
 *     -I <clang-resource>/include -I include \
 *     libc-min/tests/host_locale_test.c \
 *     libc-min/src/{stdio,time,string,stdlib,ctype,errno,locale,\
 *     wchar,wctype,malloc}.c crt/utfconv.c -o /tmp/host_locale_test
 * (missing OS symbols -- open/read/write -- come from the host libc;
 * the environment table and all locale/tz logic are libc-min's). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <locale.h>
#include <langinfo.h>
#include <wchar.h>
#include <wctype.h>
extern long syscall(long, ...);
static void say(const char *s) {
  size_t n = 0;
  while (s[n]) n++;
  syscall(1L, 1L, (long)s, (long)n);
}
static int fails;
#define CHECK(c) do { if (!(c)) { say("FAIL " #c "\n"); fails++; } } while (0)
#define CHECK_STR(got, want) do { if (strcmp(got, want) != 0) { \
  say("FAIL str got=["); say(got); say("] want=["); say(want); say("]\n"); \
  fails++; } } while (0)

/* device stubs */
void *VirtualAlloc(void *a, size_t s, unsigned t, unsigned p) {
  (void)a; (void)t; (void)p;
  long r = syscall(9L, 0L, (long)s, 3L, 0x22L, -1L, 0L);
  return r < 0 && r > -4096 ? 0 : (void *)r;
}
int VirtualFree(void *a, size_t s, unsigned t) {
  (void)t;
  return syscall(11L, (long)a, (long)s) == 0;
}
void InitializeCriticalSection(void *c) { (void)c; }
void EnterCriticalSection(void *c) { (void)c; }
void LeaveCriticalSection(void *c) { (void)c; }
void DeleteCriticalSection(void *c) { (void)c; }
int InterlockedCompareExchange(volatile int *t, int e, int c) {
  int o = *t;
  if (o == c) *t = e;
  return o;
}
int InterlockedExchange(volatile int *t, int v) {
  int o = *t;
  *t = v;
  return o;
}
unsigned GetLastError(void) { return 0; }
/* stdio/stdlib link stubs (rename/tmpfile/random paths, unused here) */
char *__wince_resolve_path(const char *p) { (void)p; return 0; }
unsigned short *__wince_resolved_to_utf16(const char *p) {
  (void)p;
  return 0;
}
int __wince_unlink_resolved(const char *p) { (void)p; return -1; }
int __wince_move_file_resolved(const char *a, const char *b) {
  (void)a; (void)b;
  return -1;
}
unsigned GetFileAttributesW(const unsigned short *p) {
  (void)p;
  return 0xFFFFFFFFu;
}
int rand_s(unsigned *v) { *v = 12345; return 0; }
void Sleep(unsigned ms) { (void)ms; }
unsigned GetTickCount(void) { return 123456; }
int QueryPerformanceCounter(long long *c) { *c = 123456789; return 1; }
int QueryPerformanceFrequency(long long *f) { *f = 1000000; return 1; }
void GetSystemTimeAsFileTime(void *ft) {
  unsigned long long ticks = (1797033600ULL + 11644473600ULL) * 10000000ULL;
  ((unsigned *)ft)[0] = (unsigned)ticks;
  ((unsigned *)ft)[1] = (unsigned)(ticks >> 32);
}
/* Configurable device zone: bias minutes added to local to get UTC.
 * Default: no device zone (invalid). */
static int device_bias = 0x7fffffff;
unsigned GetTimeZoneInformation(void *info) {
  if (device_bias == 0x7fffffff)
    return 0xFFFFFFFFu;
  unsigned char *p = info;
  for (int i = 0; i < 172; i++) p[i] = 0;
  *(int *)p = device_bias;                 /* Bias */
  unsigned short *name = (unsigned short *)(p + 4);
  name[0] = 'J'; name[1] = 'S'; name[2] = 'T'; /* StandardName */
  /* StandardDate/DaylightDate months stay 0: no DST. */
  return 1; /* TIME_ZONE_ID_STANDARD */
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
  if (tz) setenv("TZ", tz, 1);
  else unsetenv("TZ");
  tzset();
}

int main(void) {
  char buf[256];
  struct tm tmv;
  time_t t;

  /* --- fixed zone JST-9 --- */
  set_tz("JST-9");
  t = 0;
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_hour == 9 && tmv.tm_mday == 1 && tmv.tm_isdst == 0);
  CHECK(tmv.tm_gmtoff == 32400);
  CHECK_STR(tmv.tm_zone, "JST");
  CHECK(timezone == -32400 && daylight == 0);
  CHECK_STR(tzname[0], "JST");
  strftime(buf, sizeof buf, "%Y-%m-%d %H:%M %Z %z %:z", &tmv);
  CHECK_STR(buf, "1970-01-01 09:00 JST +0900 +09:00");
  tmv.tm_isdst = -1;
  CHECK(mktime(&tmv) == 0);

  /* angle-bracket name, half-hour offset */
  set_tz("<+0530>-5:30");
  t = 0;
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_hour == 5 && tmv.tm_min == 30 && tmv.tm_gmtoff == 19800);
  CHECK_STR(tmv.tm_zone, "+0530");

  /* --- US DST rules --- */
  set_tz("EST5EDT,M3.2.0/2,M11.1.0/2");
  CHECK(timezone == 18000 && daylight == 1);
  CHECK_STR(tzname[0], "EST");
  CHECK_STR(tzname[1], "EDT");
  t = utc(2026, 7, 1, 12, 0, 0);
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_hour == 8 && tmv.tm_isdst == 1 && tmv.tm_gmtoff == -14400);
  CHECK_STR(tmv.tm_zone, "EDT");
  strftime(buf, sizeof buf, "%Z %z", &tmv);
  CHECK_STR(buf, "EDT -0400");
  t = utc(2026, 1, 15, 12, 0, 0);
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_hour == 7 && tmv.tm_isdst == 0 && tmv.tm_gmtoff == -18000);
  /* spring forward 2026-03-08 02:00 EST = 07:00 UTC */
  t = utc(2026, 3, 8, 6, 59, 59);
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_hour == 1 && tmv.tm_isdst == 0);
  t = utc(2026, 3, 8, 7, 0, 0);
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_hour == 3 && tmv.tm_isdst == 1);
  /* fall back 2026-11-01 02:00 EDT = 06:00 UTC */
  t = utc(2026, 11, 1, 5, 59, 59);
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_hour == 1 && tmv.tm_min == 59 && tmv.tm_isdst == 1);
  t = utc(2026, 11, 1, 6, 0, 0);
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_hour == 1 && tmv.tm_min == 0 && tmv.tm_isdst == 0);
  /* mktime: ambiguous 01:30, hint decides; default is DST */
  memset(&tmv, 0, sizeof tmv);
  tmv.tm_year = 126; tmv.tm_mon = 10; tmv.tm_mday = 1;
  tmv.tm_hour = 1; tmv.tm_min = 30; tmv.tm_isdst = -1;
  CHECK(mktime(&tmv) == utc(2026, 11, 1, 5, 30, 0));
  CHECK(tmv.tm_isdst == 1);
  memset(&tmv, 0, sizeof tmv);
  tmv.tm_year = 126; tmv.tm_mon = 10; tmv.tm_mday = 1;
  tmv.tm_hour = 1; tmv.tm_min = 30; tmv.tm_isdst = 0;
  CHECK(mktime(&tmv) == utc(2026, 11, 1, 6, 30, 0));
  /* mktime: nonexistent 02:30 shifts forward to 03:30 EDT */
  memset(&tmv, 0, sizeof tmv);
  tmv.tm_year = 126; tmv.tm_mon = 2; tmv.tm_mday = 8;
  tmv.tm_hour = 2; tmv.tm_min = 30; tmv.tm_isdst = -1;
  CHECK(mktime(&tmv) == utc(2026, 3, 8, 7, 30, 0));
  CHECK(tmv.tm_hour == 3 && tmv.tm_isdst == 1);
  /* mktime/localtime round trip across the year */
  for (int mo = 1; mo <= 12; mo++) {
    t = utc(2026, mo, 15, 12, 0, 0);
    localtime_r(&t, &tmv);
    tmv.tm_isdst = -1;
    CHECK(mktime(&tmv) == t);
  }

  /* --- southern hemisphere --- */
  set_tz("NZST-12NZDT,M9.5.0/2,M4.1.0/3");
  t = utc(2026, 1, 15, 0, 0, 0);
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_isdst == 1 && tmv.tm_gmtoff == 13 * 3600);
  CHECK_STR(tmv.tm_zone, "NZDT");
  t = utc(2026, 7, 15, 0, 0, 0);
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_isdst == 0 && tmv.tm_gmtoff == 12 * 3600);

  /* --- Jn rules, UTC-suffix transition time --- */
  set_tz("CST6CDT,J96/2,J302/2");
  t = utc(2026, 4, 6, 7, 59, 59); /* J96 = Apr 6; 02:00 CST = 08:00Z */
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_isdst == 0);
  t = utc(2026, 4, 6, 8, 0, 0);
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_isdst == 1 && tmv.tm_hour == 3);
  set_tz("EST5EDT,M3.2.0/7z,M11.1.0/6z");
  t = utc(2026, 3, 8, 6, 59, 59);
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_isdst == 0);
  t = utc(2026, 3, 8, 7, 0, 0);
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_isdst == 1);

  /* --- TZ="" is UTC; garbage is UTC; unset uses device --- */
  set_tz("");
  t = 0;
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_hour == 0 && tmv.tm_gmtoff == 0);
  CHECK_STR(tzname[0], "UTC");
  set_tz("not a zone!!");
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_gmtoff == 0);
  set_tz(NULL); /* device stub: invalid -> UTC */
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_gmtoff == 0);
  device_bias = -540; /* JST */
  tzset();
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_hour == 9 && tmv.tm_gmtoff == 32400);
  CHECK_STR(tzname[0], "JST");
  CHECK(timezone == -32400);
  device_bias = 0x7fffffff;

  /* setenv without tzset is picked up by localtime */
  setenv("TZ", "JST-9", 1);
  t = 0;
  localtime_r(&t, &tmv);
  CHECK(tmv.tm_hour == 9);

  /* --- tzfile: synthetic v2 file, footer JST-9 --- */
  {
    /* One transition at t=1000000000 from LMT (+8:00) to JST (+9:00),
     * footer rule JST-9 governs after the last transition. */
    unsigned char file[512];
    size_t n = 0;
    /* header helper via byte writes */
    #define PUT32(v) do { unsigned _v = (v); \
      file[n++] = _v >> 24; file[n++] = _v >> 16; \
      file[n++] = _v >> 8; file[n++] = _v; } while (0)
    for (int block = 0; block < 2; block++) {
      memcpy(file + n, "TZif2", 5); n += 5;
      for (int i = 0; i < 15; i++) file[n++] = 0;
      PUT32(0); PUT32(0); PUT32(0); /* isut, isstd, leap */
      PUT32(1);                     /* timecnt */
      PUT32(2);                     /* typecnt */
      PUT32(8);                     /* charcnt "LMT\0JST\0" */
      if (block == 0) {
        PUT32(1000000000u);         /* v1 transition */
      } else {
        PUT32(0); PUT32(1000000000u); /* v2 64-bit transition */
      }
      file[n++] = 1;                /* type index */
      PUT32(8 * 3600); file[n++] = 0; file[n++] = 0; /* LMT */
      PUT32(9 * 3600); file[n++] = 0; file[n++] = 4; /* JST */
      memcpy(file + n, "LMT\0JST\0", 8); n += 8;
    }
    memcpy(file + n, "\nJST-9\n", 7); n += 7;
    #undef PUT32
    FILE *f = fopen("/tmp/host_locale_tzfile", "wb");
    CHECK(f != NULL);
    if (f) {
      CHECK(fwrite(file, 1, n, f) == n);
      fclose(f);
    }
    set_tz("/tmp/host_locale_tzfile");
    t = 0; /* before first transition: first standard type (LMT) */
    localtime_r(&t, &tmv);
    CHECK(tmv.tm_gmtoff == 8 * 3600);
    CHECK_STR(tmv.tm_zone, "LMT");
    t = 1000000000;
    localtime_r(&t, &tmv);
    CHECK(tmv.tm_gmtoff == 9 * 3600);
    CHECK_STR(tmv.tm_zone, "JST");
    t = utc(2040, 1, 1, 0, 0, 0); /* footer rule */
    localtime_r(&t, &tmv);
    CHECK(tmv.tm_gmtoff == 9 * 3600 && tmv.tm_hour == 9);
    CHECK(timezone == -9 * 3600 && daylight == 0);
  }

  /* Real tzfiles when the host has zoneinfo (public IANA data;
   * skipped where absent).  Exercises TZDIR lookup and the v2/v3
   * transition table + footer of production files. */
  {
    FILE *probe = fopen("/usr/share/zoneinfo/Asia/Tokyo", "rb");
    if (probe) {
      fclose(probe);
      setenv("TZDIR", "/usr/share/zoneinfo", 1);
      set_tz("Asia/Tokyo");
      t = utc(2026, 12, 12, 0, 0, 0);
      localtime_r(&t, &tmv);
      CHECK(tmv.tm_hour == 9 && tmv.tm_gmtoff == 32400);
      CHECK_STR(tmv.tm_zone, "JST");
      set_tz("America/New_York");
      t = utc(2026, 7, 1, 12, 0, 0);
      localtime_r(&t, &tmv);
      CHECK(tmv.tm_hour == 8 && tmv.tm_isdst == 1);
      CHECK_STR(tmv.tm_zone, "EDT");
      t = utc(2026, 1, 15, 12, 0, 0);
      localtime_r(&t, &tmv);
      CHECK(tmv.tm_hour == 7 && tmv.tm_isdst == 0);
      CHECK_STR(tmv.tm_zone, "EST");
      /* footer rule past the last recorded transition */
      t = utc(2045, 7, 1, 12, 0, 0);
      localtime_r(&t, &tmv);
      CHECK(tmv.tm_isdst == 1 && tmv.tm_gmtoff == -14400);
      unsetenv("TZDIR");
    }
  }

  /* --- locales --- */
  set_tz("JST-9");
  CHECK_STR(setlocale(LC_ALL, "C"), "C");
  t = utc(2026, 12, 12, 3, 4, 5); /* Saturday; 12:04 JST */
  localtime_r(&t, &tmv);
  strftime(buf, sizeof buf, "%A %B %p", &tmv);
  CHECK_STR(buf, "Saturday December PM");
  struct lconv *lc = localeconv();
  CHECK_STR(lc->decimal_point, ".");
  CHECK_STR(lc->thousands_sep, "");
  CHECK(lc->frac_digits == 127);

  CHECK_STR(setlocale(LC_ALL, "ja_JP.UTF-8"), "ja_JP.UTF-8");
  strftime(buf, sizeof buf, "%Y年%m月%d日 %A %B %p", &tmv);
  CHECK_STR(buf, "2026年12月12日 土曜日 12月 午後");
  strftime(buf, sizeof buf, "%a %b", &tmv);
  CHECK_STR(buf, "土 12月");
  lc = localeconv();
  CHECK_STR(lc->decimal_point, ".");
  CHECK_STR(lc->thousands_sep, ",");
  CHECK(lc->grouping[0] == 3 && lc->grouping[1] == 0);
  CHECK_STR(lc->int_curr_symbol, "JPY ");
  CHECK(lc->frac_digits == 0);
  CHECK_STR(nl_langinfo(MON_1), "1月");
  CHECK_STR(nl_langinfo(DAY_1), "日曜日");
  CHECK_STR(nl_langinfo(CODESET), "UTF-8");
  CHECK_STR(nl_langinfo(AM_STR), "午前");

  CHECK_STR(setlocale(LC_ALL, "en_US.utf8"), "en_US.UTF-8");
  strftime(buf, sizeof buf, "%A %B %p %x", &tmv);
  CHECK_STR(buf, "Saturday December PM 12/12/2026");
  lc = localeconv();
  CHECK_STR(lc->currency_symbol, "$");
  CHECK_STR(lc->int_curr_symbol, "USD ");
  CHECK(lc->frac_digits == 2);

  /* unknown locales fail visibly and leave the locale unchanged */
  CHECK(setlocale(LC_ALL, "xx_YY.UTF-8") == NULL);
  CHECK(setlocale(LC_ALL, "ja_JP.eucjp") == NULL);
  CHECK_STR(setlocale(LC_ALL, NULL), "en_US.UTF-8");

  /* per-category + composite round trip */
  CHECK_STR(setlocale(LC_ALL, "C"), "C");
  CHECK_STR(setlocale(LC_TIME, "ja_JP"), "ja_JP.UTF-8");
  const char *composite = setlocale(LC_ALL, NULL);
  CHECK(strstr(composite, "LC_TIME=ja_JP.UTF-8") != NULL);
  char saved[256];
  strcpy(saved, composite);
  CHECK_STR(setlocale(LC_ALL, "en_US"), "en_US.UTF-8");
  CHECK(setlocale(LC_ALL, saved) != NULL);
  CHECK_STR(setlocale(LC_TIME, NULL), "ja_JP.UTF-8");
  CHECK_STR(setlocale(LC_NUMERIC, NULL), "C");
  strftime(buf, sizeof buf, "%B", &tmv);
  CHECK_STR(buf, "12月"); /* LC_TIME ja, rest C */

  /* environment resolution for "" */
  setlocale(LC_ALL, "C");
  setenv("LANG", "ja_JP.UTF-8", 1);
  CHECK_STR(setlocale(LC_ALL, ""), "ja_JP.UTF-8");
  setenv("LC_TIME", "en_US", 1);
  CHECK(setlocale(LC_ALL, "") != NULL);
  CHECK_STR(setlocale(LC_TIME, NULL), "en_US.UTF-8");
  CHECK_STR(setlocale(LC_NUMERIC, NULL), "ja_JP.UTF-8");
  setenv("LANG", "xx_YY", 1);
  unsetenv("LC_TIME");
  CHECK(setlocale(LC_ALL, "") == NULL); /* visible failure */
  unsetenv("LANG");
  CHECK_STR(setlocale(LC_ALL, ""), "C");

  /* newlocale/uselocale: thread locale overrides global for
   * strftime/localeconv; strftime_l takes it explicitly */
  setlocale(LC_ALL, "C");
  locale_t ja = newlocale(LC_ALL_MASK, "ja_JP.UTF-8", NULL);
  CHECK(ja != NULL);
  strftime_l(buf, sizeof buf, "%B %A", &tmv, ja);
  CHECK_STR(buf, "12月 土曜日");
  strftime(buf, sizeof buf, "%B", &tmv);
  CHECK_STR(buf, "December"); /* global still C */
  locale_t prev = uselocale(ja);
  CHECK(prev == LC_GLOBAL_LOCALE);
  strftime(buf, sizeof buf, "%B", &tmv);
  CHECK_STR(buf, "12月");
  CHECK_STR(localeconv()->int_curr_symbol, "JPY ");
  CHECK(uselocale(prev) == ja);
  CHECK(newlocale(LC_ALL_MASK, "xx_YY", NULL) == NULL);
  /* category mask + base reuse */
  locale_t mixed = newlocale(LC_TIME_MASK, "ja_JP", NULL);
  CHECK(mixed != NULL);
  strftime_l(buf, sizeof buf, "%B", &tmv, mixed);
  CHECK_STR(buf, "12月");
  locale_t mixed2 = newlocale(LC_NUMERIC_MASK, "en_US", mixed);
  CHECK(mixed2 == mixed);
  freelocale(mixed);
  freelocale(ja);

  /* LC_CTYPE: wide classification/conversion */
  CHECK(iswalpha(0x3042));        /* あ */
  CHECK(iswalpha(0x6F22));        /* 漢 */
  CHECK(!iswalpha(0x3002));       /* 。 */
  CHECK(towlower(L'A') == L'a');
  CHECK(towupper(L'a') == L'A');
  CHECK(iswspace(0x3000));        /* ideographic space */

  if (fails == 0)
    say("host_locale_test PASS\n");
  return fails ? 1 : 0;
}
