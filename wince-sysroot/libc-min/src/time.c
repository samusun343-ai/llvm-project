/*===-- time.c - WinCE minimal libc time surface (Phase 3a) ------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Wall clock: GetSystemTimeAsFileTime (100ns since 1601, UTC).
 * Monotonic: QueryPerformanceCounter/Frequency, falling back to
 * GetTickCount with 32-bit wrap extension.  Civil-date conversion is
 * the standard days-from-civil algorithm (proleptic Gregorian, exact
 * for the full time_t range used here).  No time-zone database:
 * localtime is UTC (see time.h).
 *
 *===----------------------------------------------------------------------===*/
#include "libc_internal.h"

#include <errno.h>
#include <string.h>
#include <time.h>

static char utc_name[] = "UTC";
char *tzname[2] = {utc_name, utc_name};
long timezone = 0;
int daylight = 0;
void tzset(void) {}

/* Seconds between 1601-01-01 and 1970-01-01. */
#define FILETIME_UNIX_EPOCH 11644473600LL

static int64_t qpc_freq(void) {
  static int64_t freq = -1;
  if (freq < 0) {
    int64_t f = 0;
    freq = (QueryPerformanceFrequency(&f) && f > 0) ? f : 0;
  }
  return freq;
}

static int64_t monotonic_ns(void) {
  int64_t freq = qpc_freq();
  if (freq > 0) {
    int64_t count = 0;
    if (QueryPerformanceCounter(&count)) {
      /* Split to avoid overflow: count/freq seconds plus remainder. */
      int64_t sec = count / freq;
      int64_t rem = count % freq;
      return sec * 1000000000LL + rem * 1000000000LL / freq;
    }
  }
  /* GetTickCount wraps every 2^32 ms; extend with a high word.
   * Single-thread premise (threads OFF): a racing update could lose
   * a wrap, which is why QPC is preferred whenever it exists. */
  static uint32_t last_ms;
  static uint64_t high_ms;
  uint32_t now_ms = GetTickCount();
  if (now_ms < last_ms)
    high_ms += 1ULL << 32;
  last_ms = now_ms;
  return (int64_t)(high_ms + now_ms) * 1000000LL;
}

static int64_t realtime_ns(void) {
  WINCE_FILETIME ft;
  GetSystemTimeAsFileTime(&ft);
  uint64_t ticks = ((uint64_t)ft.high << 32) | ft.low; /* 100ns units */
  int64_t unix_ticks = (int64_t)ticks - FILETIME_UNIX_EPOCH * 10000000LL;
  return unix_ticks * 100LL;
}

int clock_gettime(clockid_t clk, struct timespec *ts) {
  if (!ts) {
    errno = EFAULT;
    return -1;
  }
  int64_t ns;
  switch (clk) {
  case CLOCK_REALTIME:
    ns = realtime_ns();
    break;
  case CLOCK_MONOTONIC:
  case CLOCK_PROCESS_CPUTIME_ID:
  case CLOCK_THREAD_CPUTIME_ID:
    /* No per-process CPU clock on the device; monotonic elapsed is
     * the honest approximation and is what steady_clock needs. */
    ns = monotonic_ns();
    break;
  default:
    errno = EINVAL;
    return -1;
  }
  ts->tv_sec = ns / 1000000000LL;
  ts->tv_nsec = (long)(ns % 1000000000LL);
  if (ts->tv_nsec < 0) {
    ts->tv_nsec += 1000000000L;
    ts->tv_sec -= 1;
  }
  return 0;
}

int clock_getres(clockid_t clk, struct timespec *res) {
  if (clk != CLOCK_REALTIME && clk != CLOCK_MONOTONIC &&
      clk != CLOCK_PROCESS_CPUTIME_ID && clk != CLOCK_THREAD_CPUTIME_ID) {
    errno = EINVAL;
    return -1;
  }
  if (res) {
    /* FILETIME granularity is 100ns; QPC is at least that fine in
     * practice, GetTickCount fallback is 1ms.  Report the coarser
     * bound that always holds. */
    res->tv_sec = 0;
    res->tv_nsec = qpc_freq() > 0 ? 100 : 1000000;
  }
  return 0;
}

int timespec_get(struct timespec *ts, int base) {
  if (base == TIME_UTC)
    return clock_gettime(CLOCK_REALTIME, ts) == 0 ? TIME_UTC : 0;
  if (base == TIME_MONOTONIC)
    return clock_gettime(CLOCK_MONOTONIC, ts) == 0 ? TIME_MONOTONIC : 0;
  return 0;
}

time_t time(time_t *timer) {
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  if (timer)
    *timer = ts.tv_sec;
  return ts.tv_sec;
}

double difftime(time_t end, time_t beginning) {
  return (double)(end - beginning);
}

clock_t clock(void) {
  /* CLOCKS_PER_SEC is 1e6: report monotonic microseconds since an
   * arbitrary origin (first call), wrapping as clock_t requires. */
  static int64_t origin_ns = -1;
  int64_t ns = monotonic_ns();
  if (origin_ns < 0)
    origin_ns = ns;
  return (clock_t)((ns - origin_ns) / 1000);
}

/* sys/times.h: no per-process CPU accounting and no children, so
 * tms_utime is monotonic elapsed milliseconds (the
 * _SC_CLK_TCK == 1000 tick) and the rest are zero. */
struct tms {
  clock_t tms_utime;
  clock_t tms_stime;
  clock_t tms_cutime;
  clock_t tms_cstime;
};

clock_t times(struct tms *buf) {
  static int64_t origin_ns = -1;
  int64_t ns = monotonic_ns();
  if (origin_ns < 0)
    origin_ns = ns;
  clock_t elapsed_ms = (clock_t)((ns - origin_ns) / 1000000);
  if (buf) {
    buf->tms_utime = elapsed_ms;
    buf->tms_stime = 0;
    buf->tms_cutime = 0;
    buf->tms_cstime = 0;
  }
  return elapsed_ms;
}

int nanosleep(const struct timespec *req, struct timespec *rem) {
  if (!req || req->tv_sec < 0 || req->tv_nsec < 0 || req->tv_nsec >= 1000000000L) {
    errno = EINVAL;
    return -1;
  }
  int64_t total_ms = req->tv_sec * 1000 + (req->tv_nsec + 999999) / 1000000;
  while (total_ms > 0) {
    DWORD chunk = total_ms > 0x7fffffffLL ? 0x7fffffffu : (DWORD)total_ms;
    Sleep(chunk);
    total_ms -= chunk;
  }
  if (rem) {
    rem->tv_sec = 0;
    rem->tv_nsec = 0;
  }
  return 0;
}

/* --- civil date conversion (proleptic Gregorian) --- */

/* Days since 1970-01-01 for a civil date. */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = (unsigned)(y - era * 400);              /* [0, 399] */
  unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;  /* [0, 146096] */
  return era * 146097 + (int64_t)doe - 719468;
}

static void civil_from_days(int64_t z, int64_t *y, unsigned *m, unsigned *d) {
  z += 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  unsigned doe = (unsigned)(z - era * 146097);           /* [0, 146096] */
  unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t yy = (int64_t)yoe + era * 400;
  unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  unsigned mp = (5 * doy + 2) / 153;                     /* [0, 11] */
  *d = doy - (153 * mp + 2) / 5 + 1;
  *m = mp + (mp < 10 ? 3 : -9);
  *y = yy + (*m <= 2);
}

struct tm *gmtime_r(const time_t *timer, struct tm *result) {
  if (!timer || !result) {
    errno = EINVAL;
    return NULL;
  }
  int64_t t = *timer;
  int64_t days = t / 86400;
  int64_t secs = t % 86400;
  if (secs < 0) {
    secs += 86400;
    days -= 1;
  }
  int64_t year;
  unsigned month, mday;
  civil_from_days(days, &year, &month, &mday);
  result->tm_sec = (int)(secs % 60);
  result->tm_min = (int)((secs / 60) % 60);
  result->tm_hour = (int)(secs / 3600);
  result->tm_mday = (int)mday;
  result->tm_mon = (int)month - 1;
  result->tm_year = (int)(year - 1900);
  /* 1970-01-01 was a Thursday (wday 4). */
  int64_t wday = (days + 4) % 7;
  result->tm_wday = (int)(wday < 0 ? wday + 7 : wday);
  result->tm_yday =
      (int)(days - days_from_civil(year, 1, 1));
  result->tm_isdst = 0;
  result->tm_gmtoff = 0;
  result->tm_zone = utc_name;
  return result;
}

struct tm *localtime_r(const time_t *timer, struct tm *result) {
  return gmtime_r(timer, result); /* no tz database: UTC, see time.h */
}

static struct tm static_tm;
struct tm *gmtime(const time_t *timer) { return gmtime_r(timer, &static_tm); }
struct tm *localtime(const time_t *timer) {
  return localtime_r(timer, &static_tm);
}

time_t timegm(struct tm *tm) {
  if (!tm) {
    errno = EINVAL;
    return (time_t)-1;
  }
  int64_t days = days_from_civil(tm->tm_year + 1900, (unsigned)tm->tm_mon + 1,
                                 (unsigned)tm->tm_mday);
  time_t t = days * 86400 + tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec;
  /* Normalise the caller's struct, as mktime does. */
  struct tm norm;
  if (gmtime_r(&t, &norm))
    *tm = norm;
  return t;
}

time_t mktime(struct tm *tm) { return timegm(tm); } /* local == UTC */

static const char *const wday_names[] = {"Sun", "Mon", "Tue", "Wed",
                                         "Thu", "Fri", "Sat"};
static const char *const wday_full[] = {"Sunday",   "Monday", "Tuesday",
                                        "Wednesday", "Thursday", "Friday",
                                        "Saturday"};
static const char *const mon_names[] = {"Jan", "Feb", "Mar", "Apr",
                                        "May", "Jun", "Jul", "Aug",
                                        "Sep", "Oct", "Nov", "Dec"};
static const char *const mon_full[] = {"January", "February", "March",
                                       "April",   "May",      "June",
                                       "July",    "August",   "September",
                                       "October", "November", "December"};

char *asctime_r(const struct tm *tm, char *buf) {
  if (!tm || !buf)
    return NULL;
  /* "Www Mmm dd hh:mm:ss yyyy\n\0" -- 26 bytes, per C standard. */
  const char *wd = wday_names[((tm->tm_wday % 7) + 7) % 7];
  const char *mn = mon_names[((tm->tm_mon % 12) + 12) % 12];
  char *p = buf;
  for (int i = 0; i < 3; i++)
    *p++ = wd[i];
  *p++ = ' ';
  for (int i = 0; i < 3; i++)
    *p++ = mn[i];
  *p++ = ' ';
  *p++ = tm->tm_mday < 10 ? ' ' : (char)('0' + tm->tm_mday / 10);
  *p++ = (char)('0' + tm->tm_mday % 10);
  *p++ = ' ';
  int fields[3] = {tm->tm_hour, tm->tm_min, tm->tm_sec};
  for (int i = 0; i < 3; i++) {
    *p++ = (char)('0' + fields[i] / 10);
    *p++ = (char)('0' + fields[i] % 10);
    *p++ = i < 2 ? ':' : ' ';
  }
  int year = tm->tm_year + 1900;
  char ybuf[16];
  int yi = 0;
  if (year == 0)
    ybuf[yi++] = '0';
  int neg = year < 0;
  unsigned uy = neg ? (unsigned)-year : (unsigned)year;
  char rev[16];
  int ri = 0;
  while (uy) {
    rev[ri++] = (char)('0' + uy % 10);
    uy /= 10;
  }
  if (neg)
    ybuf[yi++] = '-';
  while (ri)
    ybuf[yi++] = rev[--ri];
  ybuf[yi] = 0;
  for (int i = 0; ybuf[i]; i++)
    *p++ = ybuf[i];
  *p++ = '\n';
  *p = 0;
  return buf;
}

static char static_asctime[32];
char *asctime(const struct tm *tm) { return asctime_r(tm, static_asctime); }

char *ctime_r(const time_t *timer, char *buf) {
  struct tm tm;
  if (!gmtime_r(timer, &tm))
    return NULL;
  return asctime_r(&tm, buf);
}
char *ctime(const time_t *timer) {
  struct tm tm;
  if (!gmtime_r(timer, &tm))
    return NULL;
  return asctime(&tm);
}

/* --- strftime: C locale, the conversion set libc++/OSS use --- */

struct fmt_out {
  char *buf;
  size_t max;
  size_t len; /* would-be length, excluding NUL */
};

static void fmt_putc(struct fmt_out *o, char c) {
  if (o->len + 1 < o->max)
    o->buf[o->len] = c;
  o->len++;
}
static void fmt_puts(struct fmt_out *o, const char *s) {
  while (*s)
    fmt_putc(o, *s++);
}
static void fmt_num(struct fmt_out *o, long value, int width, char pad) {
  char rev[24];
  int ri = 0;
  int neg = value < 0;
  unsigned long uv = neg ? (unsigned long)-value : (unsigned long)value;
  if (uv == 0)
    rev[ri++] = '0';
  while (uv) {
    rev[ri++] = (char)('0' + uv % 10);
    uv /= 10;
  }
  int total = ri + neg;
  if (pad == '0' && neg)
    fmt_putc(o, '-');
  for (int i = total; i < width; i++)
    fmt_putc(o, pad);
  if (pad != '0' && neg)
    fmt_putc(o, '-');
  while (ri)
    fmt_putc(o, rev[--ri]);
}

static void fmt_conv(struct fmt_out *o, char spec, const struct tm *tm);

static void fmt_recurse(struct fmt_out *o, const char *fmt,
                        const struct tm *tm) {
  for (const char *p = fmt; *p; p++) {
    if (*p == '%' && p[1]) {
      fmt_conv(o, *++p, tm);
    } else {
      fmt_putc(o, *p);
    }
  }
}

static void fmt_conv(struct fmt_out *o, char spec, const struct tm *tm) {
  int hour12 = tm->tm_hour % 12;
  if (hour12 == 0)
    hour12 = 12;
  switch (spec) {
  case 'a': fmt_puts(o, wday_names[((tm->tm_wday % 7) + 7) % 7]); break;
  case 'A': fmt_puts(o, wday_full[((tm->tm_wday % 7) + 7) % 7]); break;
  case 'b':
  case 'h': fmt_puts(o, mon_names[((tm->tm_mon % 12) + 12) % 12]); break;
  case 'B': fmt_puts(o, mon_full[((tm->tm_mon % 12) + 12) % 12]); break;
  case 'c': fmt_recurse(o, "%a %b %e %H:%M:%S %Y", tm); break;
  case 'C': fmt_num(o, (tm->tm_year + 1900) / 100, 2, '0'); break;
  case 'd': fmt_num(o, tm->tm_mday, 2, '0'); break;
  case 'D': fmt_recurse(o, "%m/%d/%y", tm); break;
  case 'e': fmt_num(o, tm->tm_mday, 2, ' '); break;
  case 'F': fmt_recurse(o, "%Y-%m-%d", tm); break;
  case 'H': fmt_num(o, tm->tm_hour, 2, '0'); break;
  case 'I': fmt_num(o, hour12, 2, '0'); break;
  case 'j': fmt_num(o, tm->tm_yday + 1, 3, '0'); break;
  case 'k': fmt_num(o, tm->tm_hour, 2, ' '); break;
  case 'l': fmt_num(o, hour12, 2, ' '); break;
  case 'm': fmt_num(o, tm->tm_mon + 1, 2, '0'); break;
  case 'M': fmt_num(o, tm->tm_min, 2, '0'); break;
  case 'n': fmt_putc(o, '\n'); break;
  case 'p': fmt_puts(o, tm->tm_hour < 12 ? "AM" : "PM"); break;
  case 'P': fmt_puts(o, tm->tm_hour < 12 ? "am" : "pm"); break;
  case 'r': fmt_recurse(o, "%I:%M:%S %p", tm); break;
  case 'R': fmt_recurse(o, "%H:%M", tm); break;
  case 's': {
    struct tm copy = *tm;
    fmt_num(o, (long)timegm(&copy), 1, '0');
    break;
  }
  case 'S': fmt_num(o, tm->tm_sec, 2, '0'); break;
  case 't': fmt_putc(o, '\t'); break;
  case 'T': fmt_recurse(o, "%H:%M:%S", tm); break;
  case 'u': fmt_num(o, tm->tm_wday == 0 ? 7 : tm->tm_wday, 1, '0'); break;
  case 'U': fmt_num(o, (tm->tm_yday - tm->tm_wday + 7) / 7, 2, '0'); break;
  case 'w': fmt_num(o, tm->tm_wday, 1, '0'); break;
  case 'W':
    fmt_num(o, (tm->tm_yday - ((tm->tm_wday + 6) % 7) + 7) / 7, 2, '0');
    break;
  case 'x': fmt_recurse(o, "%m/%d/%y", tm); break;
  case 'X': fmt_recurse(o, "%H:%M:%S", tm); break;
  case 'y': fmt_num(o, ((tm->tm_year % 100) + 100) % 100, 2, '0'); break;
  case 'Y': fmt_num(o, tm->tm_year + 1900, 4, '0'); break;
  case 'z': fmt_puts(o, "+0000"); break;
  case 'Z': fmt_puts(o, "UTC"); break;
  case '%': fmt_putc(o, '%'); break;
  default:
    fmt_putc(o, '%');
    fmt_putc(o, spec);
    break;
  }
}

size_t strftime(char *__restrict__ s, size_t maxsize,
                const char *__restrict__ format,
                const struct tm *__restrict__ tm) {
  if (!s || !format || !tm || maxsize == 0)
    return 0;
  struct fmt_out o = {s, maxsize, 0};
  fmt_recurse(&o, format, tm);
  if (o.len >= maxsize)
    return 0; /* does not fit, per C standard */
  s[o.len] = 0;
  return o.len;
}

#include <sys/time.h>
int gettimeofday(struct timeval *tv, struct timezone *tz) {
  if (tv) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    tv->tv_sec = ts.tv_sec;
    tv->tv_usec = ts.tv_nsec / 1000;
  }
  if (tz) {
    tz->tz_minuteswest = 0;
    tz->tz_dsttime = 0;
  }
  return 0;
}

/* --- MSVC CRT names (design/msvc.md).  The underscore variables
 * are separate storage mirroring the POSIX ones at startup;
 * localtime is UTC here, so they stay 0/0/{"UTC","UTC"}. --- */

long _timezone = 0;
int _daylight = 0;
static char utc_name2[] = "UTC";
char *_tzname[2] = {utc_name2, utc_name2};

void _tzset(void) { tzset(); }

/* _strdate: "MM/DD/YY", _strtime: "HH:MM:SS" (localtime = UTC). */
char *_strdate(char *buf) {
  time_t t = time(NULL);
  struct tm tmv;
  localtime_r(&t, &tmv);
  strftime(buf, 9, "%m/%d/%y", &tmv);
  return buf;
}

char *_strtime(char *buf) {
  time_t t = time(NULL);
  struct tm tmv;
  localtime_r(&t, &tmv);
  strftime(buf, 9, "%H:%M:%S", &tmv);
  return buf;
}
