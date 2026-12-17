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
// MSVC mirrors (stage L7), defined in src/time/wince/, reached
// through private weak hooks in those same TUs so referencing
// tzset alone does not pull the mirror objects in.  Weak-
// referencing the public _tzname/_timezone/_daylight variables
// directly would poison them: a COFF weak-external definition
// satisfies the symbol, the defining archive member is never
// extracted, and strong references bind to address 0.
extern "C" char **__wince_tzname_mirror(void) __attribute__((weak));
extern "C" long *__wince_timezone_mirror(void) __attribute__((weak));
extern "C" int *__wince_daylight_mirror(void) __attribute__((weak));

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
  if (&__wince_tzname_mirror != nullptr) {
    char **mirror = __wince_tzname_mirror();
    mirror[0] = tz_std_name_buf;
    mirror[1] = tz_dst_name_buf;
  }
  if (&__wince_timezone_mirror != nullptr)
    *__wince_timezone_mirror() = timezone;
  if (&__wince_daylight_mirror != nullptr)
    *__wince_daylight_mirror() = daylight;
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

// Civil fields as if UTC, with out-of-range fields normalised
// arithmetically (tm_mon may be any int, tm_mday/hour/min/sec may
// overflow their usual ranges).  Returns false when the result
// cannot be represented back into a struct tm (normalised tm_year
// would not fit in int); the bound matches the generic LLVM libc
// update_from_seconds range so mktime/timegm agree with it.
// Field magnitudes are bounded by int, so every intermediate fits
// in int64_t.
bool civil_seconds(const struct tm *tm, int64_t *out) {
  int64_t year = static_cast<int64_t>(tm->tm_year) + 1900;
  int64_t mon = tm->tm_mon;
  int64_t q = mon >= 0 ? mon / 12 : -((-mon + 11) / 12);
  int64_t r = mon - q * 12; // [0, 11]
  year += q;
  int64_t days = days_from_civil(year, static_cast<unsigned>(r) + 1, 1) +
                 (static_cast<int64_t>(tm->tm_mday) - 1);
  int64_t secs = days * 86400 + static_cast<int64_t>(tm->tm_hour) * 3600 +
                 static_cast<int64_t>(tm->tm_min) * 60 + tm->tm_sec;
  constexpr int64_t kMaxSecs = 2147483647LL * 31622400LL;
  constexpr int64_t kMinSecs = -2147483648LL * 31622400LL;
  if (secs > kMaxSecs || secs < kMinSecs)
    return false;
  *out = secs;
  return true;
}

time_t timegm_internal(struct tm *tm) {
  int64_t secs;
  if (!civil_seconds(tm, &secs))
    return static_cast<time_t>(-1);
  time_t t = static_cast<time_t>(secs);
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
  int64_t secs;
  if (!civil_seconds(tm, &secs)) {
    libc_errno = EOVERFLOW;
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
  int64_t civil_secs;
  if (!civil_seconds(&as_utc, &civil_secs)) {
    libc_errno = EOVERFLOW;
    return static_cast<time_t>(-1);
  }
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
//
// Conversion syntax: % [flags] [width] [E|O] [:...] spec, where
// flags are any of 0 + - _ ^ # and width is a decimal minimum
// field width.  This matches the generic LLVM libc strftime_core
// semantics (width replaces the default pad length, '0' forces
// zero padding, '+' forces a sign on year/century conversions
// whose value or width exceeds the default width, string
// conversions space-pad to the width, composite conversions pad
// their first numeric field so the whole conversion reaches the
// width, out-of-range weekday/month names print "?", and %z/%Z
// print nothing when tm_isdst < 0) while keeping the LC_TIME
// locale names/formats this layer exists for.
//
// Only the fields a conversion actually needs are read: in
// particular tm_zone/tm_gmtoff are touched only for %Z/%z (and
// only when tm_isdst >= 0), so a tm with uninitialised extension
// fields is safe for every other conversion.

namespace {

struct FmtOut {
  char *buf;
  size_t max;
  size_t len; // would-be length, excluding NUL
  const LocaleData *loc;
};

struct FmtOpts {
  int width = 0;      // minimum field width when width_set
  bool width_set = false;
  bool zero = false;  // '0' flag
  bool plus = false;  // '+' flag
  bool nopad = false; // '-' flag
  bool space = false; // '_' flag
  bool upper = false; // '^' flag
  bool swapcase = false; // '#' flag
  int colons = 0;     // %:z / %::z / %:::z
};

void fmt_putc(FmtOut *o, char c) {
  if (o->len + 1 < o->max)
    o->buf[o->len] = c;
  ++o->len;
}
size_t fmt_strlen(const char *s) {
  size_t n = 0;
  while (s[n])
    ++n;
  return n;
}
void fmt_puts_raw(FmtOut *o, const char *s, const FmtOpts &opts) {
  for (; *s; ++s) {
    char c = *s;
    if (opts.upper && c >= 'a' && c <= 'z')
      c = static_cast<char>(c - 'a' + 'A');
    else if (opts.swapcase && c >= 'a' && c <= 'z')
      c = static_cast<char>(c - 'a' + 'A');
    else if (opts.swapcase && c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
    fmt_putc(o, c);
  }
}
// String conversion: space-pad on the left to the field width.
void fmt_str(FmtOut *o, const char *s, const FmtOpts &opts) {
  if (opts.width_set && !opts.nopad) {
    size_t n = fmt_strlen(s);
    for (int i = static_cast<int>(n); i < opts.width; ++i)
      fmt_putc(o, ' ');
  }
  fmt_puts_raw(o, s, opts);
}
void fmt_str_lower(FmtOut *o, const char *s, const FmtOpts &opts) {
  char lower[64];
  size_t i = 0;
  for (; s[i] && i + 1 < sizeof(lower); ++i)
    lower[i] = s[i] >= 'A' && s[i] <= 'Z'
                   ? static_cast<char>(s[i] - 'A' + 'a')
                   : s[i];
  lower[i] = 0;
  fmt_str(o, lower, opts);
}

// Numeric conversion.  default_width/default_pad are the
// conversion's usual padding; an explicit width replaces the pad
// length.  plus_threshold > 0 marks year-like conversions where
// the '+' flag may force a sign (value above the threshold, or a
// width above the default width).
void fmt_num(FmtOut *o, int64_t value, int default_width, char default_pad,
             const FmtOpts &opts, int64_t plus_threshold = 0) {
  char rev[24];
  int ri = 0;
  bool neg = value < 0;
  uint64_t uv = neg ? static_cast<uint64_t>(-(value + 1)) + 1
                    : static_cast<uint64_t>(value);
  if (uv == 0)
    rev[ri++] = '0';
  while (uv) {
    rev[ri++] = static_cast<char>('0' + uv % 10);
    uv /= 10;
  }
  char sign = 0;
  if (neg)
    sign = '-';
  else if (opts.plus && plus_threshold > 0 &&
           (value > plus_threshold ||
            (opts.width_set && opts.width > default_width)))
    sign = '+';
  int width = opts.nopad ? 0
              : opts.width_set ? opts.width
                               : default_width;
  if (width < 0)
    width = 0;
  char pad = opts.zero ? '0' : opts.space ? ' ' : default_pad;
  int total = ri + (sign ? 1 : 0);
  if (pad == '0' && sign)
    fmt_putc(o, sign);
  for (int i = total; i < width; ++i)
    fmt_putc(o, pad);
  if (pad != '0' && sign)
    fmt_putc(o, sign);
  while (ri)
    fmt_putc(o, rev[--ri]);
}

// Options for the first numeric field of a composite conversion:
// the width applies to the whole conversion, so the first field
// is padded to (width - trailing length); a width at or below
// the trailing length removes its padding entirely.
FmtOpts fmt_first_opts(const FmtOpts &opts, int trailing_len) {
  FmtOpts first = opts;
  if (opts.width_set)
    first.width = opts.width - trailing_len;
  return first;
}
// Options for the remaining fields of a composite conversion:
// default padding, but flags still apply (e.g. %026c zero-pads
// the %e day).
FmtOpts fmt_rest_opts(const FmtOpts &opts) {
  FmtOpts rest = opts;
  rest.width = 0;
  rest.width_set = false;
  return rest;
}

bool fmt_is_leap(int64_t y) {
  return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

// ISO 8601 week date from tm_year/tm_yday/tm_wday only (the
// fields the conversion is defined on).
void fmt_iso(const struct tm *tm, int64_t *iso_year, int *iso_week) {
  int64_t year = static_cast<int64_t>(tm->tm_year) + 1900;
  int wday = ((tm->tm_wday % 7) + 7) % 7; // 0=Sunday
  int iso_day = wday == 0 ? 7 : wday;     // 1=Monday .. 7=Sunday
  int diy = fmt_is_leap(year) ? 366 : 365;
  // Ordinal (0-based, may leave the year) of this week's Thursday;
  // the ISO year is the year that Thursday falls in.
  int thursday = tm->tm_yday + (4 - iso_day);
  int64_t iy = year + (thursday < 0 ? -1 : thursday >= diy ? 1 : 0);
  int thursday_iso = thursday + (iy < year
                                     ? (fmt_is_leap(year - 1) ? 366 : 365)
                                 : iy > year ? -diy
                                             : 0);
  // Weekday of Jan 4 of the ISO year, from Jan 1 of this year.
  int jan1_wday = (((wday - tm->tm_yday) % 7) + 7) % 7;
  int jan4_offset = 3 + (iy < year ? -(fmt_is_leap(year - 1) ? 366 : 365)
                        : iy > year ? diy
                                    : 0);
  int jan4_wday = (((jan1_wday + jan4_offset) % 7) + 7) % 7;
  int jan4_iso_day = jan4_wday == 0 ? 7 : jan4_wday;
  int week1_thursday = 3 + (4 - jan4_iso_day);
  *iso_year = iy;
  *iso_week = (thursday_iso - week1_thursday) / 7 + 1;
}

void fmt_recurse(FmtOut *o, const char *fmt, const struct tm *tm,
                 const FmtOpts &inherit);

// Render a locale format string, then space-pad the whole result
// to the field width (composite %c/%x/%X with a width).
void fmt_composite(FmtOut *o, const char *fmt, const struct tm *tm,
                   const FmtOpts &opts) {
  char tmp[1024];
  FmtOut sub;
  sub.buf = tmp;
  sub.max = sizeof(tmp);
  sub.len = 0;
  sub.loc = o->loc;
  fmt_recurse(&sub, fmt, tm, fmt_rest_opts(opts));
  size_t stored = sub.len < sizeof(tmp) - 1 ? sub.len : sizeof(tmp) - 1;
  tmp[stored] = 0;
  if (opts.width_set && !opts.nopad) {
    for (int i = static_cast<int>(sub.len); i < opts.width; ++i)
      fmt_putc(o, ' ');
  }
  for (size_t i = 0; i < stored; ++i)
    fmt_putc(o, tmp[i]);
  if (sub.len > stored)
    o->len += sub.len - stored; // count what did not fit the temp
}

bool fmt_streq(const char *a, const char *b) {
  while (*a && *a == *b) {
    ++a;
    ++b;
  }
  return *a == *b;
}

void fmt_conv(FmtOut *o, char spec, const FmtOpts &opts,
              const struct tm *tm, const char *raw, size_t raw_len) {
  const LocaleData *loc = o->loc;
  int hour12 = ((tm->tm_hour % 12) + 11) % 12 + 1;
  switch (spec) {
  case 'a':
    fmt_str(o,
            tm->tm_wday >= 0 && tm->tm_wday <= 6 ? loc->abday[tm->tm_wday]
                                                 : "?",
            opts);
    break;
  case 'A':
    fmt_str(o,
            tm->tm_wday >= 0 && tm->tm_wday <= 6 ? loc->day[tm->tm_wday]
                                                 : "?",
            opts);
    break;
  case 'b':
  case 'h':
    fmt_str(o,
            tm->tm_mon >= 0 && tm->tm_mon <= 11 ? loc->abmon[tm->tm_mon]
                                                : "?",
            opts);
    break;
  case 'B':
    fmt_str(o,
            tm->tm_mon >= 0 && tm->tm_mon <= 11 ? loc->mon[tm->tm_mon] : "?",
            opts);
    break;
  case 'c':
    fmt_composite(o, loc->d_t_fmt, tm, opts);
    break;
  case 'C':
    fmt_num(o, (static_cast<int64_t>(tm->tm_year) + 1900) / 100, 2, '0',
            opts, 99);
    break;
  case 'd':
    fmt_num(o, tm->tm_mday, 2, '0', opts);
    break;
  case 'D': { // %m/%d/%y
    fmt_num(o, tm->tm_mon + 1, 2, '0', fmt_first_opts(opts, 6));
    fmt_putc(o, '/');
    fmt_num(o, tm->tm_mday, 2, '0', fmt_rest_opts(opts));
    fmt_putc(o, '/');
    fmt_num(o, ((tm->tm_year % 100) + 100) % 100, 2, '0',
            fmt_rest_opts(opts));
    break;
  }
  case 'e':
    fmt_num(o, tm->tm_mday, 2, ' ', opts);
    break;
  case 'F': { // %Y-%m-%d
    fmt_num(o, static_cast<int64_t>(tm->tm_year) + 1900, 4, '0',
            fmt_first_opts(opts, 6), 9999);
    fmt_putc(o, '-');
    fmt_num(o, tm->tm_mon + 1, 2, '0', fmt_rest_opts(opts));
    fmt_putc(o, '-');
    fmt_num(o, tm->tm_mday, 2, '0', fmt_rest_opts(opts));
    break;
  }
  case 'G':
  case 'g':
  case 'V': {
    int64_t iso_year;
    int iso_week;
    fmt_iso(tm, &iso_year, &iso_week);
    if (spec == 'G')
      fmt_num(o, iso_year, 4, '0', opts, 9999);
    else if (spec == 'g')
      fmt_num(o, ((iso_year % 100) + 100) % 100, 2, '0', opts);
    else
      fmt_num(o, iso_week, 2, '0', opts);
    break;
  }
  case 'H':
    fmt_num(o, tm->tm_hour, 2, '0', opts);
    break;
  case 'I':
    fmt_num(o, hour12, 2, '0', opts);
    break;
  case 'j':
    fmt_num(o, tm->tm_yday + 1, 3, '0', opts);
    break;
  case 'k':
    fmt_num(o, tm->tm_hour, 2, ' ', opts);
    break;
  case 'l':
    fmt_num(o, hour12, 2, ' ', opts);
    break;
  case 'm':
    fmt_num(o, tm->tm_mon + 1, 2, '0', opts);
    break;
  case 'M':
    fmt_num(o, tm->tm_min, 2, '0', opts);
    break;
  case 'n':
    fmt_putc(o, '\n');
    break;
  case 'p':
    fmt_str(o, tm->tm_hour < 12 ? loc->am_str : loc->pm_str, opts);
    break;
  case 'P':
    fmt_str_lower(o, tm->tm_hour < 12 ? loc->am_str : loc->pm_str, opts);
    break;
  case 'r': // locale 12-hour time; the C locale form is %I:%M:%S %p
    if (fmt_streq(loc->t_fmt_ampm, "%I:%M:%S %p")) {
      fmt_num(o, hour12, 2, '0', fmt_first_opts(opts, 9));
      fmt_putc(o, ':');
      fmt_num(o, tm->tm_min, 2, '0', fmt_rest_opts(opts));
      fmt_putc(o, ':');
      fmt_num(o, tm->tm_sec, 2, '0', fmt_rest_opts(opts));
      fmt_putc(o, ' ');
      fmt_str(o, tm->tm_hour < 12 ? loc->am_str : loc->pm_str,
              fmt_rest_opts(opts));
    } else {
      fmt_composite(o, loc->t_fmt_ampm, tm, opts);
    }
    break;
  case 'R': // %H:%M
    fmt_num(o, tm->tm_hour, 2, '0', fmt_first_opts(opts, 3));
    fmt_putc(o, ':');
    fmt_num(o, tm->tm_min, 2, '0', fmt_rest_opts(opts));
    break;
  case 's': {
    // Seconds since the epoch for this local time: mktime()
    // semantics, without reading tm_gmtoff/tm_zone.
    struct tm copy = *tm;
    TzGuard guard;
    tz_ensure_locked();
    int64_t civil;
    if (!civil_seconds(&copy, &civil)) {
      fmt_num(o, -1, 1, '0', opts);
      break;
    }
    long off;
    int isdst;
    const char *abbr;
    tz_offset_at(static_cast<time_t>(civil), &off, &isdst, &abbr);
    fmt_num(o, civil - off, 1, '0', opts);
    break;
  }
  case 'S':
    fmt_num(o, tm->tm_sec, 2, '0', opts);
    break;
  case 't':
    fmt_putc(o, '\t');
    break;
  case 'T': // %H:%M:%S
    fmt_num(o, tm->tm_hour, 2, '0', fmt_first_opts(opts, 6));
    fmt_putc(o, ':');
    fmt_num(o, tm->tm_min, 2, '0', fmt_rest_opts(opts));
    fmt_putc(o, ':');
    fmt_num(o, tm->tm_sec, 2, '0', fmt_rest_opts(opts));
    break;
  case 'u': {
    int wday = ((tm->tm_wday % 7) + 7) % 7;
    fmt_num(o, wday == 0 ? 7 : wday, 1, '0', opts);
    break;
  }
  case 'U':
    fmt_num(o, (tm->tm_yday - tm->tm_wday + 7) / 7, 2, '0', opts);
    break;
  case 'w':
    fmt_num(o, tm->tm_wday, 1, '0', opts);
    break;
  case 'W':
    fmt_num(o, (tm->tm_yday - ((tm->tm_wday + 6) % 7) + 7) / 7, 2, '0',
            opts);
    break;
  case 'x':
    if (fmt_streq(loc->d_fmt, "%m/%d/%y"))
      fmt_conv(o, 'D', opts, tm, raw, raw_len);
    else
      fmt_composite(o, loc->d_fmt, tm, opts);
    break;
  case 'X':
    if (fmt_streq(loc->t_fmt, "%H:%M:%S"))
      fmt_conv(o, 'T', opts, tm, raw, raw_len);
    else
      fmt_composite(o, loc->t_fmt, tm, opts);
    break;
  case 'y':
    fmt_num(o, ((tm->tm_year % 100) + 100) % 100, 2, '0', opts);
    break;
  case 'Y':
    fmt_num(o, static_cast<int64_t>(tm->tm_year) + 1900, 4, '0', opts,
            9999);
    break;
  case 'z': {
    if (tm->tm_isdst < 0)
      break; // no zone information in the tm
    char tmp[32];
    FmtOut sub;
    sub.buf = tmp;
    sub.max = sizeof(tmp);
    sub.len = 0;
    sub.loc = o->loc;
    long off = tm->tm_gmtoff;
    fmt_putc(&sub, off < 0 ? '-' : '+');
    unsigned long a = off < 0 ? static_cast<unsigned long>(-off)
                              : static_cast<unsigned long>(off);
    unsigned hh = static_cast<unsigned>(a / 3600),
             mm = static_cast<unsigned>((a / 60) % 60),
             ss = static_cast<unsigned>(a % 60);
    FmtOpts plain;
    fmt_num(&sub, static_cast<long>(hh), 2, '0', plain);
    if (opts.colons >= 1)
      fmt_putc(&sub, ':');
    fmt_num(&sub, static_cast<long>(mm), 2, '0', plain);
    if (opts.colons >= 2 || (opts.colons == 0 && ss != 0)) {
      if (opts.colons >= 2)
        fmt_putc(&sub, ':');
      fmt_num(&sub, static_cast<long>(ss), 2, '0', plain);
    }
    tmp[sub.len < sizeof(tmp) ? sub.len : sizeof(tmp) - 1] = 0;
    fmt_str(o, tmp, opts);
    break;
  }
  case 'Z': {
    if (tm->tm_isdst < 0)
      break; // no zone information in the tm
    if (tm->tm_zone && *tm->tm_zone) {
      fmt_str(o, tm->tm_zone, opts);
    } else {
      // No zone in the tm: the current zone's name.  Computed
      // here, on demand, so other conversions never read tm_zone.
      char fallback[64];
      {
        TzGuard guard;
        tz_ensure_locked();
        str_ncopy(fallback, tzname[tm->tm_isdst > 0 ? 1 : 0],
                  sizeof(fallback));
      }
      fmt_str(o, fallback, opts);
    }
    break;
  }
  case '%':
    fmt_putc(o, '%');
    break;
  default:
    // Unknown conversion: print it literally, as written.
    for (size_t i = 0; i < raw_len; ++i)
      fmt_putc(o, raw[i]);
    break;
  }
}

void fmt_recurse(FmtOut *o, const char *fmt, const struct tm *tm,
                 const FmtOpts &inherit) {
  for (const char *p = fmt; *p; ++p) {
    if (*p != '%') {
      fmt_putc(o, *p);
      continue;
    }
    const char *raw = p;
    ++p;
    if (!*p) {
      fmt_putc(o, '%');
      break;
    }
    FmtOpts opts = inherit;
    opts.width = 0;
    opts.width_set = false;
    opts.colons = 0;
    // Flags.
    for (;; ++p) {
      if (*p == '0')
        opts.zero = true;
      else if (*p == '+')
        opts.plus = true;
      else if (*p == '-')
        opts.nopad = true;
      else if (*p == '_')
        opts.space = true;
      else if (*p == '^')
        opts.upper = true;
      else if (*p == '#')
        opts.swapcase = true;
      else
        break;
    }
    // Minimum field width.
    if (*p >= '0' && *p <= '9') {
      int width = 0;
      while (*p >= '0' && *p <= '9') {
        if (width < 100000)
          width = width * 10 + (*p - '0');
        ++p;
      }
      opts.width = width;
      opts.width_set = true;
    }
    // %E/%O modifiers: no era/alternative-digit data in the
    // built-in locales, so they select the plain conversion.
    if ((*p == 'E' || *p == 'O') && p[1])
      ++p;
    while (*p == ':' && opts.colons < 3) {
      ++opts.colons;
      ++p;
    }
    if (!*p) {
      fmt_putc(o, '%');
      break;
    }
    fmt_conv(o, *p, opts, tm, raw, static_cast<size_t>(p - raw) + 1);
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
  FmtOpts inherit;
  fmt_recurse(&o, format, timeptr, inherit);
  if (o.len >= buffsz)
    return 0; // does not fit, per C standard
  buffer[o.len] = 0;
  return o.len;
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
