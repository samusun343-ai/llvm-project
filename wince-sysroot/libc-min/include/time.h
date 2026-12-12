/*===-- time.h - WinCE minimal libc (Phase 3a) --------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * coredll has no time()/localtime()/gmtime() (checked against the
 * device-generated def, read-only), so this surface is implemented in
 * src/time.c on top of GetSystemTimeAsFileTime (wall clock),
 * QueryPerformanceCounter/Frequency (monotonic) and GetTickCount
 * (fallback).  time_t is 64-bit so the 2038 boundary does not apply.
 *
 * Time zones: tzset() reads the TZ environment variable -- a POSIX
 * TZ string ("JST-9", "EST5EDT,M3.2.0/2,M11.1.0/2"), or a tzfile
 * (zoneinfo) name looked up under TZDIR, \Storage Card\zoneinfo,
 * then \zoneinfo (a leading ':' is stripped; an absolute path is
 * read as-is).  With TZ unset the device zone comes from
 * GetTimeZoneInformation @27; TZ="" or an unparseable value means
 * UTC.  localtime/mktime/ctime/strftime %Z/%z and
 * tzname/timezone/daylight all follow the selected zone.
 * strftime names/formats follow LC_TIME (see locale.h).
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_TIME_H
#define _WINCE_LIBCMIN_TIME_H

#include <stddef.h>

/* struct tm / struct timespec stay outside extern "C": libc++'s
 * <ctime>/<cwchar> both do using ::tm, which conflicts for a
 * C-linkage type (same issue as FILE in stdio.h). */
typedef long long time_t;
typedef long clock_t;
typedef int clockid_t;

#define CLOCKS_PER_SEC 1000000L
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define CLOCK_MONOTONIC_RAW 1
#define CLOCK_PROCESS_CPUTIME_ID 2
#define CLOCK_THREAD_CPUTIME_ID 3
#define TIME_UTC 1
#define TIME_MONOTONIC 2

struct timespec {
  time_t tv_sec;
  long tv_nsec;
};

struct tm {
  int tm_sec;
  int tm_min;
  int tm_hour;
  int tm_mday;
  int tm_mon;
  int tm_year;
  int tm_wday;
  int tm_yday;
  int tm_isdst;
  long tm_gmtoff;
  const char *tm_zone;
};

#ifdef __cplusplus
extern "C" {
#endif

extern char *tzname[2];
extern long timezone;
extern int daylight;

clock_t clock(void);
time_t time(time_t *timer);
double difftime(time_t end, time_t beginning);
int clock_gettime(clockid_t clk, struct timespec *ts);
int clock_getres(clockid_t clk, struct timespec *res);
int timespec_get(struct timespec *ts, int base);
int nanosleep(const struct timespec *req, struct timespec *rem);

struct tm *gmtime(const time_t *timer);
struct tm *gmtime_r(const time_t *timer, struct tm *result);
struct tm *localtime(const time_t *timer);
struct tm *localtime_r(const time_t *timer, struct tm *result);
time_t mktime(struct tm *tm);
time_t timegm(struct tm *tm);
char *asctime(const struct tm *tm);
char *asctime_r(const struct tm *tm, char *buf);
char *ctime(const time_t *timer);
char *ctime_r(const time_t *timer, char *buf);
size_t strftime(char *__restrict__ s, size_t maxsize,
                const char *__restrict__ format,
                const struct tm *__restrict__ tm);
void tzset(void);
typedef struct __wince_locale *locale_t;
size_t strftime_l(char *__restrict__ s, size_t maxsize,
                  const char *__restrict__ format,
                  const struct tm *__restrict__ tm, locale_t locale);

/* MSVC CRT names (design/msvc.md); mirrors of the POSIX variables,
 * updated by tzset. */
extern long _timezone;
extern int _daylight;
extern char *_tzname[2];
void _tzset(void);
char *_strdate(char *buf); /* "MM/DD/YY", buf >= 9 bytes */
char *_strtime(char *buf); /* "HH:MM:SS", buf >= 9 bytes */

#ifdef __cplusplus
}
#endif
#endif
