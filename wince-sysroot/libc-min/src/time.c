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
 * for the full time_t range used here).
 *
 * Time zones (tzset/localtime/mktime, see time.h): the TZ
 * environment variable in POSIX form ("JST-9",
 * "EST5EDT,M3.2.0/2,M11.1.0/2", Jn/n/Mm.w.d rules, s/z suffixes),
 * or a tzfile (zoneinfo TZif v1-v4, footer rule included) found via
 * TZDIR, \Storage Card\zoneinfo or \zoneinfo.  With TZ unset the
 * device zone is read from GetTimeZoneInformation @27; with TZ=""
 * or an unparseable value the zone is UTC.  strftime/strftime_l
 * take month/weekday names and %c/%x/%X formats from the LC_TIME
 * locale row (src/locale.c) and %Z/%z from the tm itself.
 *
 *===----------------------------------------------------------------------===*/
#include "libc_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static char utc_name[] = "UTC";
char *tzname[2] = {utc_name, utc_name};
long timezone = 0;
int daylight = 0;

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

/* --- time zone engine (tzset/localtime/mktime) --- */

struct tz_rule {
  int kind; /* 0 = Jn, 1 = zero-based day n, 2 = Mm.w.d */
  int month, week, wday, day;
  long tod;     /* transition time of day, seconds; may leave [0,86400) */
  int tod_base; /* 0 = wall before transition, 1 = standard, 2 = UTC */
};
struct tz_rules {
  char std_name[64];
  char dst_name[64];
  long std_off; /* gmtoff: seconds east of UTC */
  long dst_off;
  int has_dst;
  struct tz_rule start; /* std -> dst */
  struct tz_rule end;   /* dst -> std */
};
struct tz_type {
  long off;
  int isdst;
  char abbr[64];
};
static struct {
  struct tz_rules rules; /* POSIX spec / device / fixed zone */
  /* tzfile data; ntypes > 0 selects the file over rules, with the
   * footer rule (when present) governing times past the last
   * recorded transition. */
  int64_t *trans;
  unsigned char *trans_type;
  int ntrans;
  struct tz_type *types;
  int ntypes;
  struct tz_rules footer;
  int has_footer;
  char *tz_env_copy; /* TZ value the state was built from */
  int initialised;
} tz_state;

static void tz_reset_utc(void) {
  free(tz_state.trans);
  free(tz_state.trans_type);
  free(tz_state.types);
  tz_state.trans = NULL;
  tz_state.trans_type = NULL;
  tz_state.types = NULL;
  tz_state.ntrans = 0;
  tz_state.ntypes = 0;
  tz_state.has_footer = 0;
  memset(&tz_state.rules, 0, sizeof tz_state.rules);
  strcpy(tz_state.rules.std_name, "UTC");
  strcpy(tz_state.rules.dst_name, "UTC");
  tz_state.rules.std_off = 0;
  tz_state.rules.dst_off = 0;
  tz_state.rules.has_dst = 0;
}

/* Publish tzname/timezone/daylight (and the MSVC mirrors below)
 * from the current state.  For a tzfile the standard/DST pair is
 * the first non-DST and first DST type. */
static char tz_std_name_buf[64];
static char tz_dst_name_buf[64];
extern long _timezone;
extern int _daylight;
extern char *_tzname[2];
static void tz_publish(void) {
  const char *std_name = tz_state.rules.std_name;
  const char *dst_name = tz_state.rules.dst_name;
  long std_off = tz_state.rules.std_off;
  int has_dst = tz_state.rules.has_dst;
  if (tz_state.has_footer) {
    /* The footer rule is the current era; historical types (LMT
     * and friends) should not name the zone. */
    std_name = tz_state.footer.std_name;
    dst_name = tz_state.footer.dst_name;
    std_off = tz_state.footer.std_off;
    has_dst = tz_state.footer.has_dst;
  } else if (tz_state.ntypes > 0) {
    const struct tz_type *std_type = NULL, *dst_type = NULL;
    for (int i = 0; i < tz_state.ntypes; i++) {
      if (!tz_state.types[i].isdst && !std_type)
        std_type = &tz_state.types[i];
      if (tz_state.types[i].isdst && !dst_type)
        dst_type = &tz_state.types[i];
    }
    if (!std_type)
      std_type = &tz_state.types[0];
    std_name = std_type->abbr;
    std_off = std_type->off;
    has_dst = dst_type != NULL;
    dst_name = dst_type ? dst_type->abbr : std_name;
  }
  strncpy(tz_std_name_buf, std_name, sizeof tz_std_name_buf - 1);
  tz_std_name_buf[sizeof tz_std_name_buf - 1] = 0;
  strncpy(tz_dst_name_buf, dst_name, sizeof tz_dst_name_buf - 1);
  tz_dst_name_buf[sizeof tz_dst_name_buf - 1] = 0;
  tzname[0] = tz_std_name_buf;
  tzname[1] = tz_dst_name_buf;
  timezone = -std_off;
  daylight = has_dst ? 1 : 0;
  _tzname[0] = tz_std_name_buf;
  _tzname[1] = tz_dst_name_buf;
  _timezone = timezone;
  _daylight = daylight;
}

static int is_leap(int64_t y) {
  return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

/* UTC instant of a rule transition in a year.  offset_before is the
 * gmtoff in effect just before the transition (wall-clock base). */
static int64_t tz_rule_instant(const struct tz_rule *r, int64_t year,
                               long std_off, long offset_before) {
  int64_t days;
  if (r->kind == 0) { /* Jn: Feb 29 never counted */
    days = days_from_civil(year, 1, 1) + (r->day - 1) +
           (is_leap(year) && r->day > 59 ? 1 : 0);
  } else if (r->kind == 1) { /* n: Feb 29 counted */
    days = days_from_civil(year, 1, 1) + r->day;
  } else { /* Mm.w.d */
    int64_t first = days_from_civil(year, (unsigned)r->month, 1);
    int64_t wday = (first + 4) % 7; /* 1970-01-01 Thursday */
    if (wday < 0)
      wday += 7;
    int delta = (r->wday - (int)wday + 7) % 7;
    days = first + delta + (r->week - 1) * 7;
    if (r->week == 5) {
      unsigned m, d;
      int64_t y;
      civil_from_days(days, &y, &m, &d);
      if ((int)m != r->month)
        days -= 7; /* last occurrence */
    }
  }
  long base_off = r->tod_base == 2   ? 0
                  : r->tod_base == 1 ? std_off
                                     : offset_before;
  return days * 86400 + r->tod - base_off;
}

/* Offset/isdst/abbreviation for a rules zone at UTC time t. */
static void tz_rules_at(const struct tz_rules *z, int64_t t, long *off,
                        int *isdst, const char **abbr) {
  *off = z->std_off;
  *isdst = 0;
  *abbr = z->std_name;
  if (!z->has_dst)
    return;
  int64_t days = (t + z->std_off) / 86400;
  if ((t + z->std_off) % 86400 < 0)
    days -= 1;
  int64_t year;
  unsigned m, d;
  civil_from_days(days, &year, &m, &d);
  int64_t start =
      tz_rule_instant(&z->start, year, z->std_off, z->std_off);
  int64_t end = tz_rule_instant(&z->end, year, z->std_off, z->dst_off);
  int dst;
  if (start < end) /* northern hemisphere */
    dst = t >= start && t < end;
  else /* southern: DST spans the year boundary */
    dst = t >= start || t < end;
  if (dst) {
    *off = z->dst_off;
    *isdst = 1;
    *abbr = z->dst_name;
  }
}

static void tz_offset_at(int64_t t, long *off, int *isdst,
                         const char **abbr) {
  if (tz_state.ntypes > 0) {
    const struct tz_type *type = NULL;
    if (tz_state.ntrans == 0) {
      type = &tz_state.types[0];
    } else if (t < tz_state.trans[0]) {
      /* Before the first transition: first standard type. */
      for (int i = 0; i < tz_state.ntypes && !type; i++)
        if (!tz_state.types[i].isdst)
          type = &tz_state.types[i];
      if (!type)
        type = &tz_state.types[tz_state.trans_type[0]];
    } else if (t > tz_state.trans[tz_state.ntrans - 1] &&
               tz_state.has_footer) {
      tz_rules_at(&tz_state.footer, t, off, isdst, abbr);
      return;
    } else {
      int lo = 0, hi = tz_state.ntrans - 1;
      while (lo < hi) {
        int mid = lo + (hi - lo + 1) / 2;
        if (tz_state.trans[mid] <= t)
          lo = mid;
        else
          hi = mid - 1;
      }
      type = &tz_state.types[tz_state.trans_type[lo]];
    }
    *off = type->off;
    *isdst = type->isdst;
    *abbr = type->abbr;
    return;
  }
  tz_rules_at(&tz_state.rules, t, off, isdst, abbr);
}

/* --- POSIX TZ string parsing --- */

/* Zone name: at least 3 alphabetic chars, or <...> (may then contain
 * digits, '+' and '-').  Returns chars consumed or -1. */
static int tz_parse_name(const char *p, char *out, size_t cap) {
  size_t n = 0;
  if (*p == '<') {
    p++;
    while (*p && *p != '>') {
      char c = *p;
      int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
               (c >= '0' && c <= '9') || c == '+' || c == '-';
      if (!ok || n + 1 >= cap)
        return -1;
      out[n++] = c;
      p++;
    }
    if (*p != '>' || n == 0)
      return -1;
    out[n] = 0;
    return (int)(n + 2);
  }
  while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) {
    if (n + 1 >= cap)
      return -1;
    out[n++] = *p++;
  }
  if (n < 3)
    return -1;
  out[n] = 0;
  return (int)n;
}

/* hh[:mm[:ss]] with optional sign; the POSIX offset is what you add
 * to local time to get UTC, so the gmtoff is its negation.  When
 * tod is set the value is a time of day and keeps its sign. */
static int tz_parse_hms(const char *p, long *value, int tod) {
  const char *start = p;
  int sign = 1;
  if (*p == '-' || *p == '+') {
    sign = *p == '-' ? -1 : 1;
    p++;
  }
  if (*p < '0' || *p > '9')
    return -1;
  long fields[3] = {0, 0, 0};
  for (int i = 0; i < 3; i++) {
    long v = 0;
    int digits = 0;
    while (*p >= '0' && *p <= '9') {
      v = v * 10 + (*p++ - '0');
      if (++digits > 3 || v > 1000)
        return -1;
    }
    fields[i] = v;
    if (*p != ':' || i == 2)
      break;
    p++;
    if (*p < '0' || *p > '9')
      return -1;
  }
  if (fields[1] > 59 || fields[2] > 59)
    return -1;
  long total = fields[0] * 3600 + fields[1] * 60 + fields[2];
  if (!tod && total > 24 * 3600)
    return -1;
  if (tod && total > 167 * 3600)
    return -1;
  *value = sign * total;
  return (int)(p - start);
}

static int tz_parse_rule(const char *p, struct tz_rule *r) {
  const char *start = p;
  memset(r, 0, sizeof *r);
  r->tod = 2 * 3600;
  r->tod_base = 0;
  if (*p == 'J') {
    p++;
    long v = 0;
    if (*p < '0' || *p > '9')
      return -1;
    while (*p >= '0' && *p <= '9')
      v = v * 10 + (*p++ - '0');
    if (v < 1 || v > 365)
      return -1;
    r->kind = 0;
    r->day = (int)v;
  } else if (*p == 'M') {
    long fields[3];
    p++;
    for (int i = 0; i < 3; i++) {
      if (*p < '0' || *p > '9')
        return -1;
      long v = 0;
      while (*p >= '0' && *p <= '9')
        v = v * 10 + (*p++ - '0');
      fields[i] = v;
      if (i < 2) {
        if (*p != '.')
          return -1;
        p++;
      }
    }
    if (fields[0] < 1 || fields[0] > 12 || fields[1] < 1 ||
        fields[1] > 5 || fields[2] > 6)
      return -1;
    r->kind = 2;
    r->month = (int)fields[0];
    r->week = (int)fields[1];
    r->wday = (int)fields[2];
  } else if (*p >= '0' && *p <= '9') {
    long v = 0;
    while (*p >= '0' && *p <= '9')
      v = v * 10 + (*p++ - '0');
    if (v > 365)
      return -1;
    r->kind = 1;
    r->day = (int)v;
  } else {
    return -1;
  }
  if (*p == '/') {
    int used = tz_parse_hms(p + 1, &r->tod, 1);
    if (used < 0)
      return -1;
    p += 1 + used;
    if (*p == 's') {
      r->tod_base = 1;
      p++;
    } else if (*p == 'z' || *p == 'u' || *p == 'g') {
      r->tod_base = 2;
      p++;
    }
  }
  return (int)(p - start);
}

/* Parse a whole POSIX TZ string into rules.  0 on success.  A DST
 * name without rules gets the common northern default
 * (M3.2.0/2,M11.1.0/2); a DST offset defaults to one hour ahead. */
static int tz_parse_posix(const char *p, struct tz_rules *z) {
  memset(z, 0, sizeof *z);
  int used = tz_parse_name(p, z->std_name, sizeof z->std_name);
  if (used < 0)
    return -1;
  p += used;
  long off;
  used = tz_parse_hms(p, &off, 0);
  if (used < 0)
    return -1;
  z->std_off = -off;
  p += used;
  if (*p == 0) {
    strcpy(z->dst_name, z->std_name);
    z->dst_off = z->std_off;
    return 0;
  }
  used = tz_parse_name(p, z->dst_name, sizeof z->dst_name);
  if (used < 0)
    return -1;
  p += used;
  z->has_dst = 1;
  z->dst_off = z->std_off + 3600;
  if (*p && *p != ',') {
    used = tz_parse_hms(p, &off, 0);
    if (used < 0)
      return -1;
    z->dst_off = -off;
    p += used;
  }
  if (*p == 0) {
    tz_parse_rule("M3.2.0/2", &z->start);
    tz_parse_rule("M11.1.0/2", &z->end);
    return 0;
  }
  if (*p != ',')
    return -1;
  used = tz_parse_rule(p + 1, &z->start);
  if (used < 0)
    return -1;
  p += 1 + used;
  if (*p != ',')
    return -1;
  used = tz_parse_rule(p + 1, &z->end);
  if (used < 0)
    return -1;
  p += 1 + used;
  return *p == 0 ? 0 : -1;
}

/* --- tzfile (zoneinfo) loading --- */

static uint32_t tz_be32(const unsigned char *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | p[3];
}

struct tzfile_counts {
  uint32_t isut, isstd, leap, time, type, chars;
};
static int tzfile_header(const unsigned char *buf, size_t len, size_t at,
                         struct tzfile_counts *c, int *version) {
  if (at + 44 > len || memcmp(buf + at, "TZif", 4) != 0)
    return -1;
  *version = buf[at + 4] == 0 ? 1 : buf[at + 4] - '0';
  if (*version < 1 || *version > 4)
    return -1;
  c->isut = tz_be32(buf + at + 20);
  c->isstd = tz_be32(buf + at + 24);
  c->leap = tz_be32(buf + at + 28);
  c->time = tz_be32(buf + at + 32);
  c->type = tz_be32(buf + at + 36);
  c->chars = tz_be32(buf + at + 40);
  if (c->time > 100000 || c->type == 0 || c->type > 256 ||
      c->chars > 4096 || c->leap > 10000)
    return -1;
  return 0;
}
static size_t tzfile_block_size(const struct tzfile_counts *c, int wide) {
  return (size_t)c->time * (wide ? 8 : 4) + c->time +
         (size_t)c->type * 6 + c->chars +
         (size_t)c->leap * (wide ? 12 : 8) + c->isstd + c->isut;
}

/* Parse a tzfile image into tz_state.  0 on success. */
static int tz_load_tzfile(const unsigned char *buf, size_t len) {
  struct tzfile_counts c;
  int version;
  if (tzfile_header(buf, len, 0, &c, &version) != 0)
    return -1;
  size_t at = 44;
  int wide = 0;
  if (version >= 2) {
    size_t v1 = tzfile_block_size(&c, 0);
    if (at + v1 + 44 > len)
      return -1;
    if (tzfile_header(buf, len, at + v1, &c, &version) != 0)
      return -1;
    at += v1 + 44;
    wide = 1;
  }
  if (at + tzfile_block_size(&c, wide) > len)
    return -1;
  int64_t *trans = malloc(sizeof(int64_t) * (c.time ? c.time : 1));
  unsigned char *ttype = malloc(c.time ? c.time : 1);
  struct tz_type *types = malloc(sizeof(struct tz_type) * c.type);
  if (!trans || !ttype || !types) {
    free(trans);
    free(ttype);
    free(types);
    return -1;
  }
  const unsigned char *p = buf + at;
  for (uint32_t i = 0; i < c.time; i++) {
    if (wide) {
      uint64_t v = ((uint64_t)tz_be32(p) << 32) | tz_be32(p + 4);
      trans[i] = (int64_t)v;
      p += 8;
    } else {
      trans[i] = (int32_t)tz_be32(p);
      p += 4;
    }
    if (i > 0 && trans[i] <= trans[i - 1])
      goto fail; /* transitions must increase */
  }
  for (uint32_t i = 0; i < c.time; i++) {
    if (p[i] >= c.type)
      goto fail;
    ttype[i] = p[i];
  }
  p += c.time;
  const unsigned char *abbrs = p + (size_t)c.type * 6;
  for (uint32_t i = 0; i < c.type; i++) {
    types[i].off = (int32_t)tz_be32(p + i * 6);
    types[i].isdst = p[i * 6 + 4] != 0;
    unsigned abbrind = p[i * 6 + 5];
    if (abbrind >= c.chars)
      goto fail;
    const char *abbr = (const char *)abbrs + abbrind;
    size_t maxlen = c.chars - abbrind;
    size_t n = 0;
    while (n < maxlen && abbr[n])
      n++;
    if (n >= sizeof types[i].abbr)
      n = sizeof types[i].abbr - 1;
    memcpy(types[i].abbr, abbr, n);
    types[i].abbr[n] = 0;
    if (types[i].off < -24 * 3600 || types[i].off > 24 * 3600)
      goto fail;
  }
  tz_state.trans = trans;
  tz_state.trans_type = ttype;
  tz_state.ntrans = (int)c.time;
  tz_state.types = types;
  tz_state.ntypes = (int)c.type;
  /* Footer: "\n<TZ string>\n" after the second block (v2+). */
  size_t footer_at = at + tzfile_block_size(&c, wide);
  if (wide && footer_at < len && buf[footer_at] == '\n') {
    const unsigned char *start = buf + footer_at + 1;
    const unsigned char *end = start;
    while (end < buf + len && *end != '\n')
      end++;
    if (end > start && end - start < 256) {
      char footer[256];
      memcpy(footer, start, (size_t)(end - start));
      footer[end - start] = 0;
      if (tz_parse_posix(footer, &tz_state.footer) == 0)
        tz_state.has_footer = 1;
    }
  }
  return 0;
fail:
  free(trans);
  free(ttype);
  free(types);
  return -1;
}

static int tz_try_file(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f)
    return -1;
  unsigned char *buf = malloc(1u << 20);
  if (!buf) {
    fclose(f);
    return -1;
  }
  size_t len = fread(buf, 1, 1u << 20, f);
  int extra = fgetc(f);
  fclose(f);
  int rc = extra == EOF ? tz_load_tzfile(buf, len) : -1;
  free(buf);
  return rc;
}

/* Zone-name lookup: TZDIR, then the on-device contract locations
 * (\Storage Card\zoneinfo, \zoneinfo; design/locale.md).  Names
 * with a ".." component are refused in the search form. */
static int tz_try_zone_name(const char *name) {
  if (strstr(name, ".."))
    return -1;
  const char *dirs[3];
  dirs[0] = getenv("TZDIR");
  dirs[1] = "/Storage Card/zoneinfo";
  dirs[2] = "/zoneinfo";
  char path[512];
  for (int i = 0; i < 3; i++) {
    if (!dirs[i] || !*dirs[i])
      continue;
    size_t dl = strlen(dirs[i]), nl = strlen(name);
    if (dl + 1 + nl + 1 > sizeof path)
      continue;
    memcpy(path, dirs[i], dl);
    path[dl] = '/';
    memcpy(path + dl + 1, name, nl + 1);
    if (tz_try_file(path) == 0)
      return 0;
  }
  return -1;
}

/* --- device zone (TZ unset) --- */

static void tz_device_name(const uint16_t *wide, char *out, size_t cap,
                           const char *fallback) {
  /* The 32-unit device name may fill its field without a NUL. */
  uint16_t bounded[33];
  memcpy(bounded, wide, sizeof(uint16_t) * 32);
  bounded[32] = 0;
  if (__wince_utf16_to_utf8(out, cap, bounded) == 0) {
    strncpy(out, fallback, cap - 1);
    out[cap - 1] = 0;
  }
}
static int tz_from_device(void) {
  WINCE_TIME_ZONE_INFORMATION info;
  DWORD rc = GetTimeZoneInformation(&info);
  if (rc == 0xFFFFFFFFu)
    return -1;
  long std_off = -((long)info.bias + info.standard_bias) * 60;
  long dst_off = -((long)info.bias + info.daylight_bias) * 60;
  if (std_off < -24 * 3600 || std_off > 24 * 3600 || dst_off < -24 * 3600 ||
      dst_off > 24 * 3600)
    return -1;
  struct tz_rules *z = &tz_state.rules;
  z->std_off = std_off;
  z->dst_off = dst_off;
  tz_device_name(info.standard_name, z->std_name, sizeof z->std_name,
                 "LCL");
  tz_device_name(info.daylight_name, z->dst_name, sizeof z->dst_name,
                 z->std_name);
  /* wMonth 0 in either date means the device zone has no DST. */
  if (info.daylight_date.month >= 1 && info.daylight_date.month <= 12 &&
      info.standard_date.month >= 1 && info.standard_date.month <= 12 &&
      dst_off != std_off) {
    z->has_dst = 1;
    z->start.kind = 2;
    z->start.month = info.daylight_date.month;
    z->start.week = info.daylight_date.day ? info.daylight_date.day : 1;
    if (z->start.week > 5)
      z->start.week = 5;
    z->start.wday = info.daylight_date.day_of_week % 7;
    z->start.tod = info.daylight_date.hour * 3600L +
                   info.daylight_date.minute * 60L +
                   info.daylight_date.second;
    z->start.tod_base = 0;
    z->end.kind = 2;
    z->end.month = info.standard_date.month;
    z->end.week = info.standard_date.day ? info.standard_date.day : 1;
    if (z->end.week > 5)
      z->end.week = 5;
    z->end.wday = info.standard_date.day_of_week % 7;
    z->end.tod = info.standard_date.hour * 3600L +
                 info.standard_date.minute * 60L +
                 info.standard_date.second;
    z->end.tod_base = 0;
  }
  return 0;
}

void tzset(void) {
  const char *tz = getenv("TZ");
  free(tz_state.tz_env_copy);
  tz_state.tz_env_copy = tz ? strdup(tz) : NULL;
  tz_state.initialised = 1;
  tz_reset_utc();
  if (!tz || strcmp(tz, ":") == 0) {
    if (tz_from_device() != 0)
      tz_reset_utc(); /* no device zone: UTC, documented */
    tz_publish();
    return;
  }
  if (*tz == 0) { /* TZ="": UTC */
    tz_publish();
    return;
  }
  const char *spec = tz[0] == ':' ? tz + 1 : tz;
  struct tz_rules parsed;
  /* A POSIX TZ string first (its rule times contain '/', so it
   * cannot be told from a path by that alone); zone names and
   * paths do not parse as one ("Asia/Tokyo" has no offset after
   * the name, "/path" has no name). */
  if (tz_parse_posix(spec, &parsed) == 0) {
    tz_state.rules = parsed;
    tz_publish();
    return;
  }
  /* Absolute path as-is; otherwise a zone name to look up, then a
   * relative path as-is. */
  int absolute = spec[0] == '/' || spec[0] == '\\' ||
                 (spec[1] == ':' && (spec[2] == '/' || spec[2] == '\\'));
  if ((absolute && tz_try_file(spec) == 0) ||
      (!absolute && tz_try_zone_name(spec) == 0) ||
      (!absolute && tz_try_file(spec) == 0)) {
    tz_publish();
    return;
  }
  tz_reset_utc(); /* unknown zone / unparseable TZ: UTC, documented */
  tz_publish();
}

/* Re-read TZ when it changed since the state was built, so
 * setenv("TZ", ...) + localtime works even without an explicit
 * tzset (POSIX only requires it after tzset; this is a superset). */
static void tz_ensure(void) {
  const char *tz = getenv("TZ");
  if (!tz_state.initialised ||
      (tz == NULL) != (tz_state.tz_env_copy == NULL) ||
      (tz && tz_state.tz_env_copy && strcmp(tz, tz_state.tz_env_copy) != 0))
    tzset();
}

struct tm *localtime_r(const time_t *timer, struct tm *result) {
  if (!timer || !result) {
    errno = EINVAL;
    return NULL;
  }
  tz_ensure();
  long off;
  int isdst;
  const char *abbr;
  tz_offset_at(*timer, &off, &isdst, &abbr);
  time_t local = *timer + off;
  if (!gmtime_r(&local, result))
    return NULL;
  result->tm_isdst = isdst;
  result->tm_gmtoff = off;
  /* Point into stable storage: the rules names / type table, which
   * live until the next tzset. */
  result->tm_zone = abbr;
  return result;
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

time_t mktime(struct tm *tm) {
  if (!tm) {
    errno = EINVAL;
    return (time_t)-1;
  }
  tz_ensure();
  struct tm want = *tm;
  /* Civil time as if UTC, then try each offset the zone can take:
   * a candidate is right when localtime of the result reproduces
   * the requested fields.  Both right = ambiguous (fall back);
   * tm_isdst picks, defaulting to DST.  Neither right = nonexistent
   * (spring forward); the pre-transition offset is used, shifting
   * the result forward past the gap. */
  struct tm as_utc = want;
  time_t civil = timegm(&as_utc);
  long offs[2];
  int n_offs = 0;
  /* Collect the distinct offsets around the requested time. */
  for (int probe = -2; probe <= 2; probe++) {
    long off;
    int isdst;
    const char *abbr;
    tz_offset_at(civil + probe * 86400, &off, &isdst, &abbr);
    int seen = 0;
    for (int i = 0; i < n_offs; i++)
      if (offs[i] == off)
        seen = 1;
    if (!seen && n_offs < 2)
      offs[n_offs++] = off;
  }
  time_t best = 0;
  int found = 0;
  int best_isdst = -1;
  for (int i = 0; i < n_offs; i++) {
    time_t cand = civil - offs[i];
    struct tm back;
    if (!localtime_r(&cand, &back))
      continue;
    if (back.tm_year == as_utc.tm_year && back.tm_mon == as_utc.tm_mon &&
        back.tm_mday == as_utc.tm_mday && back.tm_hour == as_utc.tm_hour &&
        back.tm_min == as_utc.tm_min && back.tm_sec == as_utc.tm_sec) {
      if (!found ||
          (want.tm_isdst > 0 && back.tm_isdst > 0) ||
          (want.tm_isdst == 0 && back.tm_isdst == 0) ||
          (want.tm_isdst < 0 && back.tm_isdst > 0 && best_isdst == 0)) {
        best = cand;
        found = 1;
        best_isdst = back.tm_isdst;
      }
    }
  }
  if (!found) {
    /* Nonexistent local time: use the smaller (pre-transition, for
     * a spring-forward gap) offset, or the hinted one. */
    long off = offs[0];
    for (int i = 1; i < n_offs; i++)
      if (offs[i] < off)
        off = offs[i];
    if (want.tm_isdst >= 0) {
      for (int i = 0; i < n_offs; i++) {
        long o;
        int isdst;
        const char *abbr;
        tz_offset_at(civil - offs[i], &o, &isdst, &abbr);
        if ((want.tm_isdst > 0) == (isdst > 0))
          off = offs[i];
      }
    }
    best = civil - off;
  }
  struct tm norm;
  if (localtime_r(&best, &norm))
    *tm = norm;
  return best;
}

static const char *const wday_names[] = {"Sun", "Mon", "Tue", "Wed",
                                         "Thu", "Fri", "Sat"};
static const char *const mon_names[] = {"Jan", "Feb", "Mar", "Apr",
                                        "May", "Jun", "Jul", "Aug",
                                        "Sep", "Oct", "Nov", "Dec"};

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
  if (!localtime_r(timer, &tm))
    return NULL;
  return asctime_r(&tm, buf);
}
char *ctime(const time_t *timer) {
  struct tm tm;
  if (!localtime_r(timer, &tm))
    return NULL;
  return asctime(&tm);
}

/* --- strftime: LC_TIME locale names/formats, %Z/%z from the tm --- */

struct fmt_out {
  char *buf;
  size_t max;
  size_t len; /* would-be length, excluding NUL */
  const struct __wince_locale_data *loc;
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
static void fmt_puts_lower(struct fmt_out *o, const char *s) {
  for (; *s; s++)
    fmt_putc(o, *s >= 'A' && *s <= 'Z' ? (char)(*s - 'A' + 'a') : *s);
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

/* %z / %:z / %::z / %:::z from tm_gmtoff. */
static void fmt_zone_offset(struct fmt_out *o, const struct tm *tm,
                            int colons) {
  long off = tm->tm_gmtoff;
  fmt_putc(o, off < 0 ? '-' : '+');
  unsigned long a = off < 0 ? (unsigned long)-off : (unsigned long)off;
  unsigned hh = (unsigned)(a / 3600), mm = (unsigned)((a / 60) % 60),
           ss = (unsigned)(a % 60);
  fmt_num(o, (long)hh, 2, '0');
  if (colons >= 1)
    fmt_putc(o, ':');
  fmt_num(o, (long)mm, 2, '0');
  if (colons >= 2 || (colons == 0 && ss != 0)) {
    if (colons >= 2)
      fmt_putc(o, ':');
    fmt_num(o, (long)ss, 2, '0');
  }
}

static void fmt_recurse(struct fmt_out *o, const char *fmt,
                        const struct tm *tm);

static void fmt_conv(struct fmt_out *o, char spec, int colons,
                     const struct tm *tm) {
  const struct __wince_locale_data *loc = o->loc;
  int hour12 = tm->tm_hour % 12;
  if (hour12 == 0)
    hour12 = 12;
  switch (spec) {
  case 'a': fmt_puts(o, loc->abday[((tm->tm_wday % 7) + 7) % 7]); break;
  case 'A': fmt_puts(o, loc->day[((tm->tm_wday % 7) + 7) % 7]); break;
  case 'b':
  case 'h': fmt_puts(o, loc->abmon[((tm->tm_mon % 12) + 12) % 12]); break;
  case 'B': fmt_puts(o, loc->mon[((tm->tm_mon % 12) + 12) % 12]); break;
  case 'c': fmt_recurse(o, loc->d_t_fmt, tm); break;
  case 'C': fmt_num(o, (tm->tm_year + 1900) / 100, 2, '0'); break;
  case 'd': fmt_num(o, tm->tm_mday, 2, '0'); break;
  case 'D': fmt_recurse(o, "%m/%d/%y", tm); break;
  case 'e': fmt_num(o, tm->tm_mday, 2, ' '); break;
  case 'F': fmt_recurse(o, "%Y-%m-%d", tm); break;
  case 'G':
  case 'g':
  case 'V': {
    /* ISO week date: the Thursday of the current week fixes the
     * ISO year; week 1 contains Jan 4. */
    int64_t days = days_from_civil(tm->tm_year + 1900,
                                   (unsigned)tm->tm_mon + 1,
                                   (unsigned)tm->tm_mday);
    int iso_wday = tm->tm_wday == 0 ? 7 : tm->tm_wday;
    int64_t thursday = days + (4 - iso_wday);
    int64_t iso_year;
    unsigned m, d;
    civil_from_days(thursday, &iso_year, &m, &d);
    if (spec == 'G')
      fmt_num(o, (long)iso_year, 4, '0');
    else if (spec == 'g')
      fmt_num(o, (long)(((iso_year % 100) + 100) % 100), 2, '0');
    else {
      int64_t jan4 = days_from_civil(iso_year, 1, 4);
      int64_t jan4_wday = (jan4 + 4) % 7;
      if (jan4_wday < 0)
        jan4_wday += 7;
      int64_t week1_thursday =
          jan4 + (4 - (jan4_wday == 0 ? 7 : jan4_wday));
      fmt_num(o, (long)((thursday - week1_thursday) / 7 + 1), 2, '0');
    }
    break;
  }
  case 'H': fmt_num(o, tm->tm_hour, 2, '0'); break;
  case 'I': fmt_num(o, hour12, 2, '0'); break;
  case 'j': fmt_num(o, tm->tm_yday + 1, 3, '0'); break;
  case 'k': fmt_num(o, tm->tm_hour, 2, ' '); break;
  case 'l': fmt_num(o, hour12, 2, ' '); break;
  case 'm': fmt_num(o, tm->tm_mon + 1, 2, '0'); break;
  case 'M': fmt_num(o, tm->tm_min, 2, '0'); break;
  case 'n': fmt_putc(o, '\n'); break;
  case 'p': fmt_puts(o, tm->tm_hour < 12 ? loc->am_str : loc->pm_str); break;
  case 'P':
    fmt_puts_lower(o, tm->tm_hour < 12 ? loc->am_str : loc->pm_str);
    break;
  case 'r': fmt_recurse(o, loc->t_fmt_ampm, tm); break;
  case 'R': fmt_recurse(o, "%H:%M", tm); break;
  case 's': {
    struct tm copy = *tm;
    fmt_num(o, (long)(timegm(&copy) - tm->tm_gmtoff), 1, '0');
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
  case 'x': fmt_recurse(o, loc->d_fmt, tm); break;
  case 'X': fmt_recurse(o, loc->t_fmt, tm); break;
  case 'y': fmt_num(o, ((tm->tm_year % 100) + 100) % 100, 2, '0'); break;
  case 'Y': fmt_num(o, tm->tm_year + 1900, 4, '0'); break;
  case 'z': fmt_zone_offset(o, tm, colons); break;
  case 'Z':
    if (tm->tm_zone && *tm->tm_zone)
      fmt_puts(o, tm->tm_zone);
    else {
      tz_ensure();
      fmt_puts(o, tzname[tm->tm_isdst > 0 ? 1 : 0]);
    }
    break;
  case '%': fmt_putc(o, '%'); break;
  default:
    fmt_putc(o, '%');
    fmt_putc(o, spec);
    break;
  }
}

static void fmt_recurse(struct fmt_out *o, const char *fmt,
                        const struct tm *tm) {
  for (const char *p = fmt; *p; p++) {
    if (*p != '%' || !p[1]) {
      fmt_putc(o, *p);
      continue;
    }
    p++;
    /* %E/%O modifiers: no era/alternative-digit data in the built-in
     * locales, so they select the plain conversion. */
    if ((*p == 'E' || *p == 'O') && p[1])
      p++;
    int colons = 0;
    while (*p == ':' && colons < 3) {
      colons++;
      p++;
    }
    if (!*p) {
      fmt_putc(o, '%');
      break;
    }
    fmt_conv(o, *p, colons, tm);
  }
}

static size_t strftime_common(char *s, size_t maxsize, const char *format,
                              const struct tm *tm, locale_t locale) {
  if (!s || !format || !tm || maxsize == 0)
    return 0;
  struct fmt_out o = {s, maxsize, 0,
                      __wince_locale_data_for(locale, LC_TIME)};
  fmt_recurse(&o, format, tm);
  if (o.len >= maxsize)
    return 0; /* does not fit, per C standard */
  s[o.len] = 0;
  return o.len;
}

size_t strftime(char *__restrict__ s, size_t maxsize,
                const char *__restrict__ format,
                const struct tm *__restrict__ tm) {
  return strftime_common(s, maxsize, format, tm, NULL);
}

size_t strftime_l(char *__restrict__ s, size_t maxsize,
                  const char *__restrict__ format,
                  const struct tm *__restrict__ tm, locale_t locale) {
  return strftime_common(s, maxsize, format, tm, locale);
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
    tz_ensure();
    long off;
    int isdst;
    const char *abbr;
    time_t now = time(NULL);
    tz_offset_at(now, &off, &isdst, &abbr);
    tz->tz_minuteswest = (int)(-off / 60);
    tz->tz_dsttime = isdst;
  }
  return 0;
}

/* --- MSVC CRT names (design/msvc.md).  The underscore variables
 * mirror the POSIX ones; tz_publish keeps both in step on tzset. --- */

long _timezone = 0;
int _daylight = 0;
static char utc_name2[] = "UTC";
char *_tzname[2] = {utc_name2, utc_name2};

void _tzset(void) { tzset(); }

/* _strdate: "MM/DD/YY", _strtime: "HH:MM:SS" (local time). */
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
