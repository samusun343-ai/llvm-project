//===-- WinCE time zone engine ------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Ported from libc-min/src/time.c (design/locale.md); see tz.h for
// the contract.  Kept in its own object library (tz_impl) so programs
// that never touch local time do not pull the engine (or the
// GetTimeZoneInformation import) in; the time entrypoints are the
// strong references.  tzname/timezone/daylight live in their own
// entrypoint objects (src/time/wince/) so referencing one alone does
// not pull this file in; tz_publish() writes through them.
//
// The state is guarded by a spinlock: tzset frees the tzfile tables,
// and a concurrent localtime must not read them mid-free.  Internal
// helpers assume the lock is held; the public impls take it.
//
//===----------------------------------------------------------------------===//

#include "src/__support/OSUtil/wince/tz.h"

#include "hdr/errno_macros.h"
#include "hdr/locale_macros.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/OSUtil/wince/locale.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/time/wince/clock_impl.h"
#include "src/stdlib/environ_internal.h"
#include "src/string/memory_utils/inline_memcpy.h"

#include <stddef.h>
#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {

// Published by tz_publish() below; defined in src/time/wince/.
extern char *tzname[2];
extern long timezone;
extern int daylight;
// MSVC mirrors (stage L7), also defined in src/time/wince/.
// Weak so that referencing tzset alone does not pull the mirror
// objects in; when the program does reference them, tz_publish
// keeps them in step with the POSIX variables.
extern char *_tzname[2] __attribute__((weak));
extern long _timezone __attribute__((weak));
extern int _daylight __attribute__((weak));

namespace wince {
namespace {

// --- small string helpers (no entrypoint calls from the OS layer) ---
size_t str_len(const char *s) {
  size_t n = 0;
  while (s[n])
    ++n;
  return n;
}
bool str_eq(const char *a, const char *b) {
  while (*a && *a == *b) {
    ++a;
    ++b;
  }
  return *a == *b;
}
const char *str_str(const char *haystack, const char *needle) {
  if (!*needle)
    return haystack;
  for (; *haystack; ++haystack) {
    const char *h = haystack, *n = needle;
    while (*h && *n && *h == *n) {
      ++h;
      ++n;
    }
    if (!*n)
      return haystack;
  }
  return nullptr;
}
void str_copy(char *dst, const char *src) {
  while ((*dst++ = *src++) != 0)
    ;
}
void str_ncopy(char *dst, const char *src, size_t cap) {
  size_t i = 0;
  if (cap == 0)
    return;
  for (; i + 1 < cap && src[i]; ++i)
    dst[i] = src[i];
  dst[i] = 0;
}
char *str_dup(const char *s) {
  size_t n = str_len(s) + 1;
  char *copy = static_cast<char *>(heap_alloc(n));
  if (copy)
    inline_memcpy(copy, s, n);
  return copy;
}
void mem_zero(void *p, size_t n) {
  auto *b = static_cast<unsigned char *>(p);
  for (size_t i = 0; i < n; ++i)
    b[i] = 0;
}

// --- spinlock ---
volatile int32_t tz_lock_word = 0;
struct TzGuard {
  TzGuard() {
    for (int spin = 0;; ++spin) {
      if (InterlockedCompareExchange(&tz_lock_word, 1, 0) == 0)
        break;
      if (spin >= 64)
        Sleep(1);
    }
  }
  ~TzGuard() { InterlockedExchange(&tz_lock_word, 0); }
  TzGuard(const TzGuard &) = delete;
  TzGuard &operator=(const TzGuard &) = delete;
};

// --- civil date conversion (proleptic Gregorian) ---

// Days since 1970-01-01 for a civil date.
int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = static_cast<unsigned>(y - era * 400); // [0, 399]
  unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy; // [0, 146096]
  return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

void civil_from_days(int64_t z, int64_t *y, unsigned *m, unsigned *d) {
  z += 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  unsigned doe = static_cast<unsigned>(z - era * 146097); // [0, 146096]
  unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t yy = static_cast<int64_t>(yoe) + era * 400;
  unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  unsigned mp = (5 * doy + 2) / 153; // [0, 11]
  *d = doy - (153 * mp + 2) / 5 + 1;
  *m = mp + (mp < 10 ? 3 : -9);
  *y = yy + (*m <= 2);
}

char utc_name[] = "UTC";

struct tm *gmtime_r_internal(const time_t *timer, struct tm *result) {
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
  result->tm_sec = static_cast<int>(secs % 60);
  result->tm_min = static_cast<int>((secs / 60) % 60);
  result->tm_hour = static_cast<int>(secs / 3600);
  result->tm_mday = static_cast<int>(mday);
  result->tm_mon = static_cast<int>(month) - 1;
  result->tm_year = static_cast<int>(year - 1900);
  // 1970-01-01 was a Thursday (wday 4).
  int64_t wday = (days + 4) % 7;
  result->tm_wday = static_cast<int>(wday < 0 ? wday + 7 : wday);
  result->tm_yday = static_cast<int>(days - days_from_civil(year, 1, 1));
  result->tm_isdst = 0;
  result->tm_gmtoff = 0;
  result->tm_zone = utc_name;
  return result;
}

// --- time zone state ---

struct TzRule {
  int kind; // 0 = Jn, 1 = zero-based day n, 2 = Mm.w.d
  int month, week, wday, day;
  long tod;     // transition time of day, seconds; may leave [0,86400)
  int tod_base; // 0 = wall before transition, 1 = standard, 2 = UTC
};
struct TzRules {
  char std_name[64];
  char dst_name[64];
  long std_off; // gmtoff: seconds east of UTC
  long dst_off;
  int has_dst;
  TzRule start; // std -> dst
  TzRule end;   // dst -> std
};
struct TzType {
  long off;
  int isdst;
  char abbr[64];
};
struct TzState {
  TzRules rules; // POSIX spec / device / fixed zone
  // tzfile data; ntypes > 0 selects the file over rules, with the
  // footer rule (when present) governing times past the last
  // recorded transition.
  int64_t *trans;
  unsigned char *trans_type;
  int ntrans;
  TzType *types;
  int ntypes;
  TzRules footer;
  int has_footer;
  char *tz_env_copy; // TZ value the state was built from
  int initialised;
};
TzState tz_state;

void tz_reset_utc() {
  heap_free(tz_state.trans);
  heap_free(tz_state.trans_type);
  heap_free(tz_state.types);
  tz_state.trans = nullptr;
  tz_state.trans_type = nullptr;
  tz_state.types = nullptr;
  tz_state.ntrans = 0;
  tz_state.ntypes = 0;
  tz_state.has_footer = 0;
  mem_zero(&tz_state.rules, sizeof(tz_state.rules));
  str_copy(tz_state.rules.std_name, "UTC");
  str_copy(tz_state.rules.dst_name, "UTC");
  tz_state.rules.std_off = 0;
  tz_state.rules.dst_off = 0;
  tz_state.rules.has_dst = 0;
}

// Publish tzname/timezone/daylight from the current state.  For a
// tzfile the standard/DST pair is the first non-DST and first DST
// type (or the footer pair when a footer rule exists).
char tz_std_name_buf[64];
char tz_dst_name_buf[64];
void tz_publish() {
  const char *std_name = tz_state.rules.std_name;
  const char *dst_name = tz_state.rules.dst_name;
  long std_off = tz_state.rules.std_off;
  int has_dst = tz_state.rules.has_dst;
  if (tz_state.has_footer) {
    // The footer rule is the current era; historical types (LMT
    // and friends) should not name the zone.
    std_name = tz_state.footer.std_name;
    dst_name = tz_state.footer.dst_name;
    std_off = tz_state.footer.std_off;
    has_dst = tz_state.footer.has_dst;
  } else if (tz_state.ntypes > 0) {
    const TzType *std_type = nullptr, *dst_type = nullptr;
    for (int i = 0; i < tz_state.ntypes; ++i) {
      if (!tz_state.types[i].isdst && !std_type)
        std_type = &tz_state.types[i];
      if (tz_state.types[i].isdst && !dst_type)
        dst_type = &tz_state.types[i];
    }
    if (!std_type)
      std_type = &tz_state.types[0];
    std_name = std_type->abbr;
    std_off = std_type->off;
    has_dst = dst_type != nullptr;
    dst_name = dst_type ? dst_type->abbr : std_name;
  }
  str_ncopy(tz_std_name_buf, std_name, sizeof(tz_std_name_buf));
  str_ncopy(tz_dst_name_buf, dst_name, sizeof(tz_dst_name_buf));
  tzname[0] = tz_std_name_buf;
  tzname[1] = tz_dst_name_buf;
  timezone = -std_off;
  daylight = has_dst ? 1 : 0;
  if (&_tzname != nullptr) {
    _tzname[0] = tz_std_name_buf;
    _tzname[1] = tz_dst_name_buf;
  }
  if (&_timezone != nullptr)
    _timezone = timezone;
  if (&_daylight != nullptr)
    _daylight = daylight;
}

bool is_leap(int64_t y) {
  return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

// UTC instant of a rule transition in a year.  offset_before is the
// gmtoff in effect just before the transition (wall-clock base).
int64_t tz_rule_instant(const TzRule *r, int64_t year, long std_off,
                        long offset_before) {
  int64_t days;
  if (r->kind == 0) { // Jn: Feb 29 never counted
    days = days_from_civil(year, 1, 1) + (r->day - 1) +
           (is_leap(year) && r->day > 59 ? 1 : 0);
  } else if (r->kind == 1) { // n: Feb 29 counted
    days = days_from_civil(year, 1, 1) + r->day;
  } else { // Mm.w.d
    int64_t first = days_from_civil(year, static_cast<unsigned>(r->month), 1);
    int64_t wday = (first + 4) % 7; // 1970-01-01 Thursday
    if (wday < 0)
      wday += 7;
    int delta = (r->wday - static_cast<int>(wday) + 7) % 7;
    days = first + delta + (r->week - 1) * 7;
    if (r->week == 5) {
      unsigned m, d;
      int64_t y;
      civil_from_days(days, &y, &m, &d);
      if (static_cast<int>(m) != r->month)
        days -= 7; // last occurrence
    }
  }
  long base_off = r->tod_base == 2   ? 0
                  : r->tod_base == 1 ? std_off
                                     : offset_before;
  return days * 86400 + r->tod - base_off;
}

// Offset/isdst/abbreviation for a rules zone at UTC time t.
void tz_rules_at(const TzRules *z, int64_t t, long *off, int *isdst,
                 const char **abbr) {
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
  int64_t start = tz_rule_instant(&z->start, year, z->std_off, z->std_off);
  int64_t end = tz_rule_instant(&z->end, year, z->std_off, z->dst_off);
  bool dst;
  if (start < end) // northern hemisphere
    dst = t >= start && t < end;
  else // southern: DST spans the year boundary
    dst = t >= start || t < end;
  if (dst) {
    *off = z->dst_off;
    *isdst = 1;
    *abbr = z->dst_name;
  }
}

void tz_offset_at(int64_t t, long *off, int *isdst, const char **abbr) {
  if (tz_state.ntypes > 0) {
    const TzType *type = nullptr;
    if (tz_state.ntrans == 0) {
      type = &tz_state.types[0];
    } else if (t < tz_state.trans[0]) {
      // Before the first transition: first standard type.
      for (int i = 0; i < tz_state.ntypes && !type; ++i)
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

// --- POSIX TZ string parsing ---

// Zone name: at least 3 alphabetic chars, or <...> (may then contain
// digits, '+' and '-').  Returns chars consumed or -1.
int tz_parse_name(const char *p, char *out, size_t cap) {
  size_t n = 0;
  if (*p == '<') {
    ++p;
    while (*p && *p != '>') {
      char c = *p;
      bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                (c >= '0' && c <= '9') || c == '+' || c == '-';
      if (!ok || n + 1 >= cap)
        return -1;
      out[n++] = c;
      ++p;
    }
    if (*p != '>' || n == 0)
      return -1;
    out[n] = 0;
    return static_cast<int>(n + 2);
  }
  while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) {
    if (n + 1 >= cap)
      return -1;
    out[n++] = *p++;
  }
  if (n < 3)
    return -1;
  out[n] = 0;
  return static_cast<int>(n);
}

// hh[:mm[:ss]] with optional sign; the POSIX offset is what you add
// to local time to get UTC, so the gmtoff is its negation.  When
// tod is set the value is a time of day and keeps its sign.
int tz_parse_hms(const char *p, long *value, bool tod) {
  const char *start = p;
  int sign = 1;
  if (*p == '-' || *p == '+') {
    sign = *p == '-' ? -1 : 1;
    ++p;
  }
  if (*p < '0' || *p > '9')
    return -1;
  long fields[3] = {0, 0, 0};
  for (int i = 0; i < 3; ++i) {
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
    ++p;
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
  return static_cast<int>(p - start);
}

int tz_parse_rule(const char *p, TzRule *r) {
  const char *start = p;
  mem_zero(r, sizeof(*r));
  r->tod = 2 * 3600;
  r->tod_base = 0;
  if (*p == 'J') {
    ++p;
    long v = 0;
    if (*p < '0' || *p > '9')
      return -1;
    while (*p >= '0' && *p <= '9')
      v = v * 10 + (*p++ - '0');
    if (v < 1 || v > 365)
      return -1;
    r->kind = 0;
    r->day = static_cast<int>(v);
  } else if (*p == 'M') {
    long fields[3];
    ++p;
    for (int i = 0; i < 3; ++i) {
      if (*p < '0' || *p > '9')
        return -1;
      long v = 0;
      while (*p >= '0' && *p <= '9')
        v = v * 10 + (*p++ - '0');
      fields[i] = v;
      if (i < 2) {
        if (*p != '.')
          return -1;
        ++p;
      }
    }
    if (fields[0] < 1 || fields[0] > 12 || fields[1] < 1 || fields[1] > 5 ||
        fields[2] > 6)
      return -1;
    r->kind = 2;
    r->month = static_cast<int>(fields[0]);
    r->week = static_cast<int>(fields[1]);
    r->wday = static_cast<int>(fields[2]);
  } else if (*p >= '0' && *p <= '9') {
    long v = 0;
    while (*p >= '0' && *p <= '9')
      v = v * 10 + (*p++ - '0');
    if (v > 365)
      return -1;
    r->kind = 1;
    r->day = static_cast<int>(v);
  } else {
    return -1;
  }
  if (*p == '/') {
    int used = tz_parse_hms(p + 1, &r->tod, true);
    if (used < 0)
      return -1;
    p += 1 + used;
    if (*p == 's') {
      r->tod_base = 1;
      ++p;
    } else if (*p == 'z' || *p == 'u' || *p == 'g') {
      r->tod_base = 2;
      ++p;
    }
  }
  return static_cast<int>(p - start);
}

// Parse a whole POSIX TZ string into rules.  0 on success.  A DST
// name without rules gets the common northern default
// (M3.2.0/2,M11.1.0/2); a DST offset defaults to one hour ahead.
int tz_parse_posix(const char *p, TzRules *z) {
  mem_zero(z, sizeof(*z));
  int used = tz_parse_name(p, z->std_name, sizeof(z->std_name));
  if (used < 0)
    return -1;
  p += used;
  long off;
  used = tz_parse_hms(p, &off, false);
  if (used < 0)
    return -1;
  z->std_off = -off;
  p += used;
  if (*p == 0) {
    str_copy(z->dst_name, z->std_name);
    z->dst_off = z->std_off;
    return 0;
  }
  used = tz_parse_name(p, z->dst_name, sizeof(z->dst_name));
  if (used < 0)
    return -1;
  p += used;
  z->has_dst = 1;
  z->dst_off = z->std_off + 3600;
  if (*p && *p != ',') {
    used = tz_parse_hms(p, &off, false);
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

// --- tzfile (zoneinfo) loading ---

uint32_t tz_be32(const unsigned char *p) {
  return (static_cast<uint32_t>(p[0]) << 24) |
         (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | p[3];
}

struct TzfileCounts {
  uint32_t isut, isstd, leap, time, type, chars;
};
int tzfile_header(const unsigned char *buf, size_t len, size_t at,
                  TzfileCounts *c, int *version) {
  if (at + 44 > len || !(buf[at] == 'T' && buf[at + 1] == 'Z' &&
                         buf[at + 2] == 'i' && buf[at + 3] == 'f'))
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
  if (c->time > 100000 || c->type == 0 || c->type > 256 || c->chars > 4096 ||
      c->leap > 10000)
    return -1;
  return 0;
}
size_t tzfile_block_size(const TzfileCounts *c, bool wide) {
  return static_cast<size_t>(c->time) * (wide ? 8 : 4) + c->time +
         static_cast<size_t>(c->type) * 6 + c->chars +
         static_cast<size_t>(c->leap) * (wide ? 12 : 8) + c->isstd + c->isut;
}

// Parse a tzfile image into tz_state.  0 on success.
int tz_load_tzfile(const unsigned char *buf, size_t len) {
  TzfileCounts c;
  int version;
  if (tzfile_header(buf, len, 0, &c, &version) != 0)
    return -1;
  size_t at = 44;
  bool wide = false;
  if (version >= 2) {
    size_t v1 = tzfile_block_size(&c, false);
    if (at + v1 + 44 > len)
      return -1;
    if (tzfile_header(buf, len, at + v1, &c, &version) != 0)
      return -1;
    at += v1 + 44;
    wide = true;
  }
  if (at + tzfile_block_size(&c, wide) > len)
    return -1;
  auto *trans = static_cast<int64_t *>(
      heap_alloc(sizeof(int64_t) * (c.time ? c.time : 1)));
  auto *ttype =
      static_cast<unsigned char *>(heap_alloc(c.time ? c.time : 1));
  auto *types =
      static_cast<TzType *>(heap_alloc(sizeof(TzType) * c.type));
  if (!trans || !ttype || !types) {
    heap_free(trans);
    heap_free(ttype);
    heap_free(types);
    return -1;
  }
  const unsigned char *p = buf + at;
  for (uint32_t i = 0; i < c.time; ++i) {
    if (wide) {
      uint64_t v = (static_cast<uint64_t>(tz_be32(p)) << 32) | tz_be32(p + 4);
      trans[i] = static_cast<int64_t>(v);
      p += 8;
    } else {
      trans[i] = static_cast<int32_t>(tz_be32(p));
      p += 4;
    }
    if (i > 0 && trans[i] <= trans[i - 1])
      goto fail; // transitions must increase
  }
  for (uint32_t i = 0; i < c.time; ++i) {
    if (p[i] >= c.type)
      goto fail;
    ttype[i] = p[i];
  }
  p += c.time;
  {
    const unsigned char *abbrs = p + static_cast<size_t>(c.type) * 6;
    for (uint32_t i = 0; i < c.type; ++i) {
      types[i].off = static_cast<int32_t>(tz_be32(p + i * 6));
      types[i].isdst = p[i * 6 + 4] != 0;
      unsigned abbrind = p[i * 6 + 5];
      if (abbrind >= c.chars)
        goto fail;
      const char *abbr = reinterpret_cast<const char *>(abbrs) + abbrind;
      size_t maxlen = c.chars - abbrind;
      size_t n = 0;
      while (n < maxlen && abbr[n])
        ++n;
      if (n >= sizeof(types[i].abbr))
        n = sizeof(types[i].abbr) - 1;
      inline_memcpy(types[i].abbr, abbr, n);
      types[i].abbr[n] = 0;
      if (types[i].off < -24 * 3600 || types[i].off > 24 * 3600)
        goto fail;
    }
  }
  tz_state.trans = trans;
  tz_state.trans_type = ttype;
  tz_state.ntrans = static_cast<int>(c.time);
  tz_state.types = types;
  tz_state.ntypes = static_cast<int>(c.type);
  // Footer: "\n<TZ string>\n" after the second block (v2+).
  {
    size_t footer_at = at + tzfile_block_size(&c, wide);
    if (wide && footer_at < len && buf[footer_at] == '\n') {
      const unsigned char *start = buf + footer_at + 1;
      const unsigned char *end = start;
      while (end < buf + len && *end != '\n')
        ++end;
      if (end > start && end - start < 256) {
        char footer[256];
        inline_memcpy(footer, start, static_cast<size_t>(end - start));
        footer[end - start] = 0;
        if (tz_parse_posix(footer, &tz_state.footer) == 0)
          tz_state.has_footer = 1;
      }
    }
  }
  return 0;
fail:
  heap_free(trans);
  heap_free(ttype);
  heap_free(types);
  return -1;
}

int tz_try_file(const char *path) {
  auto opened = fd_open(path, OpenAccess::READ, OpenDisposition::EXISTING,
                        false);
  if (!opened)
    return -1;
  int fd = *opened;
  auto *buf = static_cast<unsigned char *>(heap_alloc(1u << 20));
  if (!buf) {
    fd_close(fd);
    return -1;
  }
  size_t len = 0;
  while (len < (1u << 20)) {
    IoResult r = fd_read(fd, buf + len, (1u << 20) - len);
    if (r.error != 0 || r.value == 0)
      break;
    len += r.value;
  }
  // One more byte would mean the file is over the cap: reject rather
  // than parse a truncated image.
  unsigned char extra;
  IoResult more = fd_read(fd, &extra, 1);
  fd_close(fd);
  int rc = (more.value == 0) ? tz_load_tzfile(buf, len) : -1;
  heap_free(buf);
  return rc;
}

// Zone-name lookup: TZDIR, then the on-device contract locations
// (\Storage Card\zoneinfo, \zoneinfo; design/locale.md).  Names
// with a ".." component are refused in the search form.
int tz_try_zone_name(const char *name) {
  if (str_str(name, ".."))
    return -1;
  const char *dirs[3];
  dirs[0] = internal::EnvironmentManager::get_instance().get("TZDIR");
  dirs[1] = "/Storage Card/zoneinfo";
  dirs[2] = "/zoneinfo";
  char path[512];
  for (int i = 0; i < 3; ++i) {
    if (!dirs[i] || !*dirs[i])
      continue;
    size_t dl = str_len(dirs[i]), nl = str_len(name);
    if (dl + 1 + nl + 1 > sizeof(path))
      continue;
    inline_memcpy(path, dirs[i], dl);
    path[dl] = '/';
    inline_memcpy(path + dl + 1, name, nl + 1);
    if (tz_try_file(path) == 0)
      return 0;
  }
  return -1;
}

// --- device zone (TZ unset) ---

void tz_device_name(const uint16_t *wide, char *out, size_t cap,
                    const char *fallback) {
  // The 32-unit device name may fill its field without a NUL.
  uint16_t bounded[33];
  inline_memcpy(bounded, wide, sizeof(uint16_t) * 32);
  bounded[32] = 0;
  if (__wince_utf16_to_utf8(out, cap, bounded) == 0)
    str_ncopy(out, fallback, cap);
}
int tz_from_device() {
  WINCE_TIME_ZONE_INFORMATION info;
  DWORD rc = GetTimeZoneInformation(&info);
  if (rc == 0xFFFFFFFFu)
    return -1;
  long std_off = -(static_cast<long>(info.bias) + info.standard_bias) * 60;
  long dst_off = -(static_cast<long>(info.bias) + info.daylight_bias) * 60;
  if (std_off < -24 * 3600 || std_off > 24 * 3600 || dst_off < -24 * 3600 ||
      dst_off > 24 * 3600)
    return -1;
  TzRules *z = &tz_state.rules;
  z->std_off = std_off;
  z->dst_off = dst_off;
  tz_device_name(info.standard_name, z->std_name, sizeof(z->std_name), "LCL");
  tz_device_name(info.daylight_name, z->dst_name, sizeof(z->dst_name),
                 z->std_name);
  // wMonth 0 in either date means the device zone has no DST.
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
                 info.standard_date.minute * 60L + info.standard_date.second;
    z->end.tod_base = 0;
  }
  return 0;
}

void tzset_locked() {
  const char *tz = internal::EnvironmentManager::get_instance().get("TZ");
  heap_free(tz_state.tz_env_copy);
  tz_state.tz_env_copy = tz ? str_dup(tz) : nullptr;
  tz_state.initialised = 1;
  tz_reset_utc();
  if (!tz || str_eq(tz, ":")) {
    if (tz_from_device() != 0)
      tz_reset_utc(); // no device zone: UTC, documented
    tz_publish();
    return;
  }
  if (*tz == 0) { // TZ="": UTC
    tz_publish();
    return;
  }
  const char *spec = tz[0] == ':' ? tz + 1 : tz;
  TzRules parsed;
  // A POSIX TZ string first (its rule times contain '/', so it
  // cannot be told from a path by that alone); zone names and
  // paths do not parse as one ("Asia/Tokyo" has no offset after
  // the name, "/path" has no name).
  if (tz_parse_posix(spec, &parsed) == 0) {
    tz_state.rules = parsed;
    tz_publish();
    return;
  }
  // Absolute path as-is; otherwise a zone name to look up, then a
  // relative path as-is.
  bool absolute = spec[0] == '/' || spec[0] == '\\' ||
                  (spec[1] == ':' && (spec[2] == '/' || spec[2] == '\\'));
  if ((absolute && tz_try_file(spec) == 0) ||
      (!absolute && tz_try_zone_name(spec) == 0) ||
      (!absolute && tz_try_file(spec) == 0)) {
    tz_publish();
    return;
  }
  tz_reset_utc(); // unknown zone / unparseable TZ: UTC, documented
  tz_publish();
}

// Re-read TZ when it changed since the state was built, so
// setenv("TZ", ...) + localtime works even without an explicit
// tzset (POSIX only requires it after tzset; this is a superset).
void tz_ensure_locked() {
  const char *tz = internal::EnvironmentManager::get_instance().get("TZ");
  if (!tz_state.initialised ||
      (tz == nullptr) != (tz_state.tz_env_copy == nullptr) ||
      (tz && tz_state.tz_env_copy && !str_eq(tz, tz_state.tz_env_copy)))
    tzset_locked();
}

struct tm *localtime_r_locked(const time_t *timer, struct tm *result) {
  tz_ensure_locked();
  long off;
  int isdst;
  const char *abbr;
  tz_offset_at(*timer, &off, &isdst, &abbr);
  time_t local = *timer + off;
  gmtime_r_internal(&local, result);
  result->tm_isdst = isdst;
  result->tm_gmtoff = off;
  // Point into stable storage: the rules names / type table, which
  // live until the next tzset.
  result->tm_zone = abbr;
  return result;
}

time_t timegm_internal(struct tm *tm) {
  int64_t days = days_from_civil(tm->tm_year + 1900,
                                 static_cast<unsigned>(tm->tm_mon) + 1,
                                 static_cast<unsigned>(tm->tm_mday));
  time_t t = days * 86400 + tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec;
  // Normalise the caller's struct, as mktime does.
  struct tm norm;
  gmtime_r_internal(&t, &norm);
  *tm = norm;
  return t;
}

} // namespace

void tzset_impl() {
  TzGuard guard;
  tzset_locked();
}

struct tm *localtime_r_impl(const time_t *timer, struct tm *result) {
  if (!timer || !result) {
    libc_errno = EINVAL;
    return nullptr;
  }
  TzGuard guard;
  return localtime_r_locked(timer, result);
}

time_t timegm_impl(struct tm *tm) {
  if (!tm) {
    libc_errno = EINVAL;
    return static_cast<time_t>(-1);
  }
  return timegm_internal(tm);
}

time_t mktime_impl(struct tm *tm) {
  if (!tm) {
    libc_errno = EINVAL;
    return static_cast<time_t>(-1);
  }
  TzGuard guard;
  tz_ensure_locked();
  struct tm want = *tm;
  // Civil time as if UTC, then try each offset the zone can take:
  // a candidate is right when localtime of the result reproduces
  // the requested fields.  Both right = ambiguous (fall back);
  // tm_isdst picks, defaulting to DST.  Neither right = nonexistent
  // (spring forward); the pre-transition offset is used, shifting
  // the result forward past the gap.
  struct tm as_utc = want;
  time_t civil = timegm_internal(&as_utc);
  long offs[2];
  int n_offs = 0;
  // Collect the distinct offsets around the requested time.
  for (int probe = -2; probe <= 2; ++probe) {
    long off;
    int isdst;
    const char *abbr;
    tz_offset_at(civil + probe * 86400, &off, &isdst, &abbr);
    bool seen = false;
    for (int i = 0; i < n_offs; ++i)
      if (offs[i] == off)
        seen = true;
    if (!seen && n_offs < 2)
      offs[n_offs++] = off;
  }
  time_t best = 0;
  bool found = false;
  int best_isdst = -1;
  for (int i = 0; i < n_offs; ++i) {
    time_t cand = civil - offs[i];
    struct tm back;
    localtime_r_locked(&cand, &back);
    if (back.tm_year == as_utc.tm_year && back.tm_mon == as_utc.tm_mon &&
        back.tm_mday == as_utc.tm_mday && back.tm_hour == as_utc.tm_hour &&
        back.tm_min == as_utc.tm_min && back.tm_sec == as_utc.tm_sec) {
      if (!found || (want.tm_isdst > 0 && back.tm_isdst > 0) ||
          (want.tm_isdst == 0 && back.tm_isdst == 0) ||
          (want.tm_isdst < 0 && back.tm_isdst > 0 && best_isdst == 0)) {
        best = cand;
        found = true;
        best_isdst = back.tm_isdst;
      }
    }
  }
  if (!found) {
    // Nonexistent local time: use the smaller (pre-transition, for
    // a spring-forward gap) offset, or the hinted one.
    long off = offs[0];
    for (int i = 1; i < n_offs; ++i)
      if (offs[i] < off)
        off = offs[i];
    if (want.tm_isdst >= 0) {
      for (int i = 0; i < n_offs; ++i) {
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
  localtime_r_locked(&best, &norm);
  *tm = norm;
  return best;
}

void tz_offset_now(long *off, int *isdst) {
  TzGuard guard;
  tz_ensure_locked();
  const char *abbr;
  time_t now = static_cast<time_t>(realtime_ns() / 1000000000LL);
  tz_offset_at(now, off, isdst, &abbr);
}

// --- strftime: LC_TIME locale names/formats, %Z/%z from the tm ---

namespace {

struct FmtOut {
  char *buf;
  size_t max;
  size_t len; // would-be length, excluding NUL
  const LocaleData *loc;
  char zone_fallback[64]; // tzname copy for %Z when tm_zone is empty
};

void fmt_putc(FmtOut *o, char c) {
  if (o->len + 1 < o->max)
    o->buf[o->len] = c;
  ++o->len;
}
void fmt_puts(FmtOut *o, const char *s) {
  while (*s)
    fmt_putc(o, *s++);
}
void fmt_puts_lower(FmtOut *o, const char *s) {
  for (; *s; ++s)
    fmt_putc(o, *s >= 'A' && *s <= 'Z' ? static_cast<char>(*s - 'A' + 'a')
                                       : *s);
}
void fmt_num(FmtOut *o, long value, int width, char pad) {
  char rev[24];
  int ri = 0;
  bool neg = value < 0;
  unsigned long uv =
      neg ? static_cast<unsigned long>(-value)
          : static_cast<unsigned long>(value);
  if (uv == 0)
    rev[ri++] = '0';
  while (uv) {
    rev[ri++] = static_cast<char>('0' + uv % 10);
    uv /= 10;
  }
  int total = ri + (neg ? 1 : 0);
  if (pad == '0' && neg)
    fmt_putc(o, '-');
  for (int i = total; i < width; ++i)
    fmt_putc(o, pad);
  if (pad != '0' && neg)
    fmt_putc(o, '-');
  while (ri)
    fmt_putc(o, rev[--ri]);
}

// %z / %:z / %::z / %:::z from tm_gmtoff.
void fmt_zone_offset(FmtOut *o, const struct tm *tm, int colons) {
  long off = tm->tm_gmtoff;
  fmt_putc(o, off < 0 ? '-' : '+');
  unsigned long a = off < 0 ? static_cast<unsigned long>(-off)
                            : static_cast<unsigned long>(off);
  unsigned hh = static_cast<unsigned>(a / 3600),
           mm = static_cast<unsigned>((a / 60) % 60),
           ss = static_cast<unsigned>(a % 60);
  fmt_num(o, static_cast<long>(hh), 2, '0');
  if (colons >= 1)
    fmt_putc(o, ':');
  fmt_num(o, static_cast<long>(mm), 2, '0');
  if (colons >= 2 || (colons == 0 && ss != 0)) {
    if (colons >= 2)
      fmt_putc(o, ':');
    fmt_num(o, static_cast<long>(ss), 2, '0');
  }
}

void fmt_recurse(FmtOut *o, const char *fmt, const struct tm *tm);

void fmt_conv(FmtOut *o, char spec, int colons, const struct tm *tm) {
  const LocaleData *loc = o->loc;
  int hour12 = tm->tm_hour % 12;
  if (hour12 == 0)
    hour12 = 12;
  switch (spec) {
  case 'a':
    fmt_puts(o, loc->abday[((tm->tm_wday % 7) + 7) % 7]);
    break;
  case 'A':
    fmt_puts(o, loc->day[((tm->tm_wday % 7) + 7) % 7]);
    break;
  case 'b':
  case 'h':
    fmt_puts(o, loc->abmon[((tm->tm_mon % 12) + 12) % 12]);
    break;
  case 'B':
    fmt_puts(o, loc->mon[((tm->tm_mon % 12) + 12) % 12]);
    break;
  case 'c':
    fmt_recurse(o, loc->d_t_fmt, tm);
    break;
  case 'C':
    fmt_num(o, (tm->tm_year + 1900) / 100, 2, '0');
    break;
  case 'd':
    fmt_num(o, tm->tm_mday, 2, '0');
    break;
  case 'D':
    fmt_recurse(o, "%m/%d/%y", tm);
    break;
  case 'e':
    fmt_num(o, tm->tm_mday, 2, ' ');
    break;
  case 'F':
    fmt_recurse(o, "%Y-%m-%d", tm);
    break;
  case 'G':
  case 'g':
  case 'V': {
    // ISO week date: the Thursday of the current week fixes the
    // ISO year; week 1 contains Jan 4.
    int64_t days = days_from_civil(tm->tm_year + 1900,
                                   static_cast<unsigned>(tm->tm_mon) + 1,
                                   static_cast<unsigned>(tm->tm_mday));
    int iso_wday = tm->tm_wday == 0 ? 7 : tm->tm_wday;
    int64_t thursday = days + (4 - iso_wday);
    int64_t iso_year;
    unsigned m, d;
    civil_from_days(thursday, &iso_year, &m, &d);
    if (spec == 'G')
      fmt_num(o, static_cast<long>(iso_year), 4, '0');
    else if (spec == 'g')
      fmt_num(o, static_cast<long>(((iso_year % 100) + 100) % 100), 2, '0');
    else {
      int64_t jan4 = days_from_civil(iso_year, 1, 4);
      int64_t jan4_wday = (jan4 + 4) % 7;
      if (jan4_wday < 0)
        jan4_wday += 7;
      int64_t week1_thursday =
          jan4 + (4 - (jan4_wday == 0 ? 7 : jan4_wday));
      fmt_num(o, static_cast<long>((thursday - week1_thursday) / 7 + 1), 2,
              '0');
    }
    break;
  }
  case 'H':
    fmt_num(o, tm->tm_hour, 2, '0');
    break;
  case 'I':
    fmt_num(o, hour12, 2, '0');
    break;
  case 'j':
    fmt_num(o, tm->tm_yday + 1, 3, '0');
    break;
  case 'k':
    fmt_num(o, tm->tm_hour, 2, ' ');
    break;
  case 'l':
    fmt_num(o, hour12, 2, ' ');
    break;
  case 'm':
    fmt_num(o, tm->tm_mon + 1, 2, '0');
    break;
  case 'M':
    fmt_num(o, tm->tm_min, 2, '0');
    break;
  case 'n':
    fmt_putc(o, '\n');
    break;
  case 'p':
    fmt_puts(o, tm->tm_hour < 12 ? loc->am_str : loc->pm_str);
    break;
  case 'P':
    fmt_puts_lower(o, tm->tm_hour < 12 ? loc->am_str : loc->pm_str);
    break;
  case 'r':
    fmt_recurse(o, loc->t_fmt_ampm, tm);
    break;
  case 'R':
    fmt_recurse(o, "%H:%M", tm);
    break;
  case 's': {
    struct tm copy = *tm;
    fmt_num(o, static_cast<long>(timegm_internal(&copy) - tm->tm_gmtoff), 1,
            '0');
    break;
  }
  case 'S':
    fmt_num(o, tm->tm_sec, 2, '0');
    break;
  case 't':
    fmt_putc(o, '\t');
    break;
  case 'T':
    fmt_recurse(o, "%H:%M:%S", tm);
    break;
  case 'u':
    fmt_num(o, tm->tm_wday == 0 ? 7 : tm->tm_wday, 1, '0');
    break;
  case 'U':
    fmt_num(o, (tm->tm_yday - tm->tm_wday + 7) / 7, 2, '0');
    break;
  case 'w':
    fmt_num(o, tm->tm_wday, 1, '0');
    break;
  case 'W':
    fmt_num(o, (tm->tm_yday - ((tm->tm_wday + 6) % 7) + 7) / 7, 2, '0');
    break;
  case 'x':
    fmt_recurse(o, loc->d_fmt, tm);
    break;
  case 'X':
    fmt_recurse(o, loc->t_fmt, tm);
    break;
  case 'y':
    fmt_num(o, ((tm->tm_year % 100) + 100) % 100, 2, '0');
    break;
  case 'Y':
    fmt_num(o, tm->tm_year + 1900, 4, '0');
    break;
  case 'z':
    fmt_zone_offset(o, tm, colons);
    break;
  case 'Z':
    if (tm->tm_zone && *tm->tm_zone)
      fmt_puts(o, tm->tm_zone);
    else
      fmt_puts(o, o->zone_fallback);
    break;
  case '%':
    fmt_putc(o, '%');
    break;
  default:
    fmt_putc(o, '%');
    fmt_putc(o, spec);
    break;
  }
}

void fmt_recurse(FmtOut *o, const char *fmt, const struct tm *tm) {
  for (const char *p = fmt; *p; ++p) {
    if (*p != '%' || !p[1]) {
      fmt_putc(o, *p);
      continue;
    }
    ++p;
    // %E/%O modifiers: no era/alternative-digit data in the built-in
    // locales, so they select the plain conversion.
    if ((*p == 'E' || *p == 'O') && p[1])
      ++p;
    int colons = 0;
    while (*p == ':' && colons < 3) {
      ++colons;
      ++p;
    }
    if (!*p) {
      fmt_putc(o, '%');
      break;
    }
    fmt_conv(o, *p, colons, tm);
  }
}

} // namespace

size_t strftime_impl(char *buffer, size_t buffsz, const char *format,
                     const struct tm *timeptr, locale_t loc) {
  if (!buffer || !format || !timeptr || buffsz == 0)
    return 0;
  FmtOut o;
  o.buf = buffer;
  o.max = buffsz;
  o.len = 0;
  o.loc = locale_data_for(loc, LC_TIME);
  o.zone_fallback[0] = 0;
  if (!timeptr->tm_zone || !*timeptr->tm_zone) {
    // %Z with no zone in the tm: the current zone's name.
    TzGuard guard;
    tz_ensure_locked();
    str_ncopy(o.zone_fallback, tzname[timeptr->tm_isdst > 0 ? 1 : 0],
              sizeof(o.zone_fallback));
  }
  fmt_recurse(&o, format, timeptr);
  if (o.len >= buffsz)
    return 0; // does not fit, per C standard
  buffer[o.len] = 0;
  return o.len;
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
