//===-- libc_l2_llvm.c - LLVM libc stage L2 check ---------------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Migration stage L2 self-check (design/libc-migration.md): printf/
// scanf in full, strtod family, minimal locale, basic time,
// setjmp, synchronous signal, libm math, and the 2-byte wchar_t
// surface (surrogate pairs, wctype, wide stdio, wide printf).
// Linked against LLVM libc + libm only (build-libc-l2-llvm.sh);
// libc-min is not linked.
//
// The result file \Storage Card\RESULT-LIBC-L2-LLVM.TXT ends with
//   LIBC-L2-LLVM DONE pass=<0|1> fail_mask=0x<hex>
// written by the first-registered atexit handler.
//
// Deliberately not asserted (stage limits, see design record):
// localtime == gmtime (tz database is stage L6), erf/erfc/lgamma/
// tgamma (missing upstream), wide scanf, popen, fenv.
//===----------------------------------------------------------------------===//

#include <errno.h>
#include <locale.h>
#include <math.h>
#include <setjmp.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>
#include <wctype.h>

static const char result_path[] = "\\Storage Card\\RESULT-LIBC-L2-LLVM.TXT";
static const char scratch_a[] = "\\Storage Card\\LIBC-L2-A.TXT";
static const char scratch_b[] = "\\Storage Card\\LIBC-L2-B.TXT";

enum {
  CHK_PRINTF = 1u << 0,
  CHK_SCANF = 1u << 1,
  CHK_STRTOD = 1u << 2,
  CHK_LOCALE = 1u << 3,
  CHK_TIME = 1u << 4,
  CHK_SETJMP = 1u << 5,
  CHK_SIGNAL = 1u << 6,
  CHK_MATH = 1u << 7,
  CHK_WCHAR_CONV = 1u << 8,
  CHK_WCTYPE = 1u << 9,
  CHK_WIDE_STDIO = 1u << 10,
  CHK_WIDE_PRINTF = 1u << 11,
  CHK_STDIO_OS = 1u << 12,
  CHK_FILE = 1u << 13,
};

static unsigned fail_mask;

static int append_line(const char *line) {
  FILE *f = fopen(result_path, "a");
  if (f == NULL)
    return -1;
  int rc = fputs(line, f);
  if (fclose(f) != 0)
    rc = EOF;
  return rc == EOF ? -1 : 0;
}


/* Stage line per check so a QEMU hang/fail localises to one check
 * (the DONE line alone did not, artifact25). */
static void stage_line(const char *name) {
  char line[96];
  snprintf(line, sizeof(line), "LIBC-L2-LLVM stage %s fail_mask=0x%x\n", name,
           fail_mask);
  append_line(line);
}

static void atexit_trailer(void) {
  char line[64];
  snprintf(line, sizeof(line), "LIBC-L2-LLVM DONE pass=%d fail_mask=0x%x\n",
           fail_mask == 0 ? 1 : 0, fail_mask);
  append_line(line);
}

static int close_d(double a, double b, double eps) {
  double d = a - b;
  if (d < 0)
    d = -d;
  return d <= eps;
}

/* Volatile inputs so math/strtod calls are real, not folded. */
static volatile double v_one = 1.0;
static volatile double v_two = 2.0;
static volatile double v_half = 0.5;
static volatile float vf_two = 2.0f;

static void check_printf(void) {
  char buf[128];
  int n = snprintf(buf, sizeof(buf), "%f|%e|%g|%lld|%llu|%05.2f|%x",
                   1.5, 12345.678, 0.0000125, -5000000000LL,
                   10000000000ULL, 3.14159, 0xdead);
  if (n != (int)strlen(buf) ||
      strcmp(buf, "1.500000|1.234568e+04|1.25e-05|-5000000000|"
                  "10000000000|03.14|dead") != 0)
    fail_mask |= CHK_PRINTF;
  int consumed = -1;
  n = snprintf(buf, sizeof(buf), "ab%nc", &consumed);
  if (n != 3 || consumed != 2 || strcmp(buf, "abc") != 0)
    fail_mask |= CHK_PRINTF;
  /* %ls with a supplementary character (U+1F600, surrogate pair)
   * must emit the 4-byte UTF-8 sequence. */
  static const wchar_t pair[] = {0xD83D, 0xDE00, 0};
  n = snprintf(buf, sizeof(buf), "[%ls]", pair);
  if (n != 6 || memcmp(buf, "[\xF0\x9F\x98\x80]", 7) != 0)
    fail_mask |= CHK_PRINTF;
  static const wchar_t kana[] = {0x3042, 0}; /* U+3042 */
  n = snprintf(buf, sizeof(buf), "%lc", (wint_t)kana[0]);
  if (n != 3 || memcmp(buf, "\xE3\x81\x82", 4) != 0)
    fail_mask |= CHK_PRINTF;
  char *dyn = NULL;
  n = asprintf(&dyn, "%s=%d", "dyn", 42);
  if (n != 6 || dyn == NULL || strcmp(dyn, "dyn=42") != 0)
    fail_mask |= CHK_PRINTF;
  free(dyn);
}

static void check_scanf(void) {
  int i = 0;
  double d = 0;
  char word[16] = {0};
  char ch = 0;
  if (sscanf("  -17 2.5 hello X", "%d %lf %15s %c", &i, &d, word, &ch) !=
          4 ||
      i != -17 || !close_d(d, 2.5, 1e-12) || strcmp(word, "hello") != 0 ||
      ch != 'X')
    fail_mask |= CHK_SCANF;
  FILE *f = fopen(scratch_a, "w+");
  if (f == NULL) {
    fail_mask |= CHK_SCANF;
    return;
  }
  fprintf(f, "123 4.5\n");
  rewind(f);
  i = 0;
  d = 0;
  if (fscanf(f, "%d %lf", &i, &d) != 2 || i != 123 || !close_d(d, 4.5, 1e-12))
    fail_mask |= CHK_SCANF;
  fclose(f);
}

static void check_strtod(void) {
  char *end = NULL;
  errno = 0;
  double d = strtod("  -1.25e2xyz", &end);
  if (!close_d(d, -125.0, 1e-12) || end == NULL || strcmp(end, "xyz") != 0)
    fail_mask |= CHK_STRTOD;
  if (!close_d(strtod("0x1.8p1", NULL), 3.0, 1e-12))
    fail_mask |= CHK_STRTOD;
  if (!isinf(strtod("inf", NULL)) || !isnan(strtod("nan", NULL)))
    fail_mask |= CHK_STRTOD;
  errno = 0;
  d = strtod("1e9999", NULL);
  if (!isinf(d) || errno != ERANGE)
    fail_mask |= CHK_STRTOD;
  if (!close_d(strtof("0.5", NULL), 0.5, 1e-9) ||
      !close_d((double)strtold("0.25", NULL), 0.25, 1e-12) ||
      !close_d(atof("3.5"), 3.5, 1e-12))
    fail_mask |= CHK_STRTOD;
  char buf[64];
  if (strfromd(buf, sizeof(buf), "%.3f", 1.5) != 5 ||
      strcmp(buf, "1.500") != 0)
    fail_mask |= CHK_STRTOD;
  wchar_t *wend = NULL;
  if (!close_d(wcstod(L"2.75!", &wend), 2.75, 1e-12) || wend == NULL ||
      wend[0] != L'!')
    fail_mask |= CHK_STRTOD;
}

static void check_locale(void) {
  /* Category numbering is the libc-min ABI, preserved on purpose. */
  if (LC_ALL != 0 || LC_COLLATE != 1 || LC_CTYPE != 2 || LC_MONETARY != 3 ||
      LC_NUMERIC != 4 || LC_TIME != 5 || LC_MESSAGES != 6)
    fail_mask |= CHK_LOCALE;
  if (setlocale(LC_ALL, "C") == NULL || setlocale(LC_ALL, NULL) == NULL ||
      strcmp(setlocale(LC_ALL, NULL), "C") != 0 ||
      setlocale(LC_ALL, "POSIX") == NULL || setlocale(LC_ALL, "") == NULL)
    fail_mask |= CHK_LOCALE;
  if (setlocale(LC_ALL, "xx_YY.invalid") != NULL ||
      setlocale(999, "C") != NULL)
    fail_mask |= CHK_LOCALE;
  struct lconv *lc = localeconv();
  if (lc == NULL || lc->decimal_point == NULL ||
      strcmp(lc->decimal_point, ".") != 0)
    fail_mask |= CHK_LOCALE;
  locale_t loc = newlocale(LC_ALL_MASK, "C", (locale_t)0);
  if (loc == (locale_t)0) {
    fail_mask |= CHK_LOCALE;
    return;
  }
  locale_t prev = uselocale(loc);
  if (prev != LC_GLOBAL_LOCALE || uselocale(NULL) != loc ||
      uselocale(LC_GLOBAL_LOCALE) != loc)
    fail_mask |= CHK_LOCALE;
  if (!close_d(strtod_l("1.5", NULL, loc), 1.5, 1e-12))
    fail_mask |= CHK_LOCALE;
  locale_t dup = duplocale(loc);
  if (dup == (locale_t)0)
    fail_mask |= CHK_LOCALE;
  else
    freelocale(dup);
  freelocale(loc);
  if (newlocale(LC_ALL_MASK, "xx_YY.invalid", (locale_t)0) != (locale_t)0)
    fail_mask |= CHK_LOCALE;
}

static void check_time(void) {
  time_t t0 = 0;
  struct tm tmv;
  if (gmtime_r(&t0, &tmv) == NULL || tmv.tm_year != 70 || tmv.tm_mon != 0 ||
      tmv.tm_mday != 1 || tmv.tm_wday != 4 || tmv.tm_hour != 0)
    fail_mask |= CHK_TIME;
  time_t t1 = 1700000000;
  if (gmtime_r(&t1, &tmv) == NULL || tmv.tm_year != 123 || tmv.tm_mon != 10 ||
      tmv.tm_mday != 14 || tmv.tm_hour != 22 || tmv.tm_min != 13 ||
      tmv.tm_sec != 20)
    fail_mask |= CHK_TIME;
  char buf[64];
  if (strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tmv) != 19 ||
      strcmp(buf, "2023-11-14 22:13:20") != 0)
    fail_mask |= CHK_TIME;
  /* mktime inverts gmtime only while localtime is UTC (stage L6
   * adds the device zone); check the pair stays inverse instead. */
  struct tm local;
  if (localtime_r(&t1, &local) == NULL || mktime(&local) != t1)
    fail_mask |= CHK_TIME;
  if (!close_d(difftime(t1, t0), 1700000000.0, 0.5))
    fail_mask |= CHK_TIME;
  if (asctime_r(&tmv, buf) == NULL || strstr(buf, "Nov 14") == NULL)
    fail_mask |= CHK_TIME;

  time_t now = time(NULL);
  if (now < 946684800)
    fail_mask |= CHK_TIME;
  struct timespec rt, m1, m2, res;
  if (clock_gettime(CLOCK_REALTIME, &rt) != 0 || rt.tv_sec < 946684800)
    fail_mask |= CHK_TIME;
  if (clock_gettime(CLOCK_MONOTONIC, &m1) != 0 ||
      clock_gettime(CLOCK_MONOTONIC, &m2) != 0 ||
      m2.tv_sec < m1.tv_sec ||
      (m2.tv_sec == m1.tv_sec && m2.tv_nsec < m1.tv_nsec))
    fail_mask |= CHK_TIME;
  errno = 0;
  if (clock_gettime(999, &rt) != -1 || errno != EINVAL)
    fail_mask |= CHK_TIME;
  if (clock_getres(CLOCK_MONOTONIC, &res) != 0 || res.tv_sec != 0 ||
      res.tv_nsec <= 0 || res.tv_nsec > 1000000)
    fail_mask |= CHK_TIME;
  struct timespec ts;
  if (timespec_get(&ts, TIME_UTC) != TIME_UTC || ts.tv_sec < 946684800 ||
      timespec_get(&ts, TIME_MONOTONIC) != TIME_MONOTONIC)
    fail_mask |= CHK_TIME;
  struct timeval tv;
  if (gettimeofday(&tv, NULL) != 0 || tv.tv_sec < 946684800)
    fail_mask |= CHK_TIME;
  struct timespec nap = {0, 2000000}; /* 2 ms */
  if (nanosleep(&nap, NULL) != 0)
    fail_mask |= CHK_TIME;
  clock_t c1 = clock();
  if (c1 == (clock_t)-1 || clock() < c1)
    fail_mask |= CHK_TIME;
  if (CLOCK_REALTIME != 0 || CLOCK_MONOTONIC != 1)
    fail_mask |= CHK_TIME;
}

static jmp_buf jb;
static sigjmp_buf sjb;

static void check_setjmp(void) {
  volatile int stage = 0;
  int v = setjmp(jb);
  if (v == 0) {
    stage = 1;
    longjmp(jb, 42);
    fail_mask |= CHK_SETJMP; /* unreachable */
  } else if (v != 42 || stage != 1) {
    fail_mask |= CHK_SETJMP;
  }
  volatile int sstage = 0;
  int sv = sigsetjmp(sjb, 1);
  if (sv == 0) {
    sstage = 1;
    siglongjmp(sjb, 7);
    fail_mask |= CHK_SETJMP; /* unreachable */
  } else if (sv != 7 || sstage != 1) {
    fail_mask |= CHK_SETJMP;
  }
}

static volatile sig_atomic_t signal_count;
static void on_signal(int sig) {
  if (sig == SIGUSR1)
    signal_count++;
}

static void check_signal(void) {
  if (SIGUSR1 != 10 || SIGINT != 2 || SIGABRT != 6)
    fail_mask |= CHK_SIGNAL;
  signal_count = 0;
  if (signal(SIGUSR1, on_signal) != SIG_DFL || raise(SIGUSR1) != 0 ||
      signal_count != 1)
    fail_mask |= CHK_SIGNAL;
  if (signal(SIGUSR1, SIG_IGN) != on_signal || raise(SIGUSR1) != 0 ||
      signal_count != 1)
    fail_mask |= CHK_SIGNAL;
  struct sigaction act, old;
  memset(&act, 0, sizeof(act));
  act.sa_handler = on_signal;
  act.sa_flags = SA_RESETHAND;
  sigemptyset(&act.sa_mask);
  if (sigaction(SIGUSR1, &act, &old) != 0 || old.sa_handler != SIG_IGN ||
      raise(SIGUSR1) != 0 || signal_count != 2)
    fail_mask |= CHK_SIGNAL;
  /* SA_RESETHAND: handler is back to SIG_DFL (do not raise it). */
  if (sigaction(SIGUSR1, NULL, &old) != 0 || old.sa_handler != SIG_DFL)
    fail_mask |= CHK_SIGNAL;
  sigset_t set;
  sigemptyset(&set);
  if (sigismember(&set, SIGUSR1) != 0 || sigaddset(&set, SIGUSR1) != 0 ||
      sigismember(&set, SIGUSR1) != 1 || sigdelset(&set, SIGUSR1) != 0 ||
      sigismember(&set, SIGUSR1) != 0)
    fail_mask |= CHK_SIGNAL;
  sigfillset(&set);
  if (sigismember(&set, SIGTERM) != 1)
    fail_mask |= CHK_SIGNAL;
  errno = 0;
  if (signal(999, on_signal) != SIG_ERR || errno != EINVAL ||
      signal(SIGKILL, on_signal) != SIG_ERR)
    fail_mask |= CHK_SIGNAL;
  errno = 0;
  if (raise(999) != -1 || errno != EINVAL)
    fail_mask |= CHK_SIGNAL;
  signal(SIGUSR1, SIG_DFL);
}

static void check_math(void) {
  double one = v_one, two = v_two, half = v_half;
  if (!close_d(sqrt(two), 1.4142135623730951, 1e-15) ||
      !close_d(sin(one) * sin(one) + cos(one) * cos(one), 1.0, 1e-15) ||
      !close_d(exp(log(two)), 2.0, 1e-15) ||
      !close_d(pow(two, 10.0), 1024.0, 1e-12) ||
      !close_d(atan2(one, one), 0.7853981633974483, 1e-15) ||
      !close_d(hypot(3.0, 4.0), 5.0, 1e-15))
    fail_mask |= CHK_MATH;
  if (floor(1.75) != 1.0 || ceil(1.25) != 2.0 || trunc(-1.75) != -1.0 ||
      round(2.5) != 3.0 || fmod(7.0, 3.0) != 1.0 ||
      remainder(7.0, 3.0) != 1.0 || fabs(-half) != 0.5)
    fail_mask |= CHK_MATH;
  /* Hyperbolic family (new in this stage, composed impl). */
  if (!close_d(sinh(one), 1.1752011936438014, 1e-14) ||
      !close_d(cosh(one), 1.5430806348152437, 1e-14) ||
      !close_d(tanh(one), 0.7615941559557649, 1e-14) ||
      !close_d(cosh(one) * cosh(one) - sinh(one) * sinh(one), 1.0, 1e-14) ||
      !close_d(asinh(one), 0.881373587019543, 1e-14) ||
      !close_d(acosh(two), 1.3169578969248166, 1e-14) ||
      !close_d(atanh(half), 0.5493061443340548, 1e-14) ||
      !close_d(sinh(asinh(two)), 2.0, 1e-14))
    fail_mask |= CHK_MATH;
  errno = 0;
  if (!isnan(acosh(half)) || errno != EDOM)
    fail_mask |= CHK_MATH;
  float ftwo = vf_two;
  if (!close_d(sqrtf(ftwo), 1.4142135, 1e-6) ||
      !close_d(sinhf(1.0f), 1.1752012, 1e-6) ||
      !close_d(expf(0.0f), 1.0, 1e-9) || !isinf(logf(0.0f)) ||
      signbit(-1.0) == 0)
    fail_mask |= CHK_MATH;
}

static void check_wchar_conv(void) {
  if (sizeof(wchar_t) != 2)
    fail_mask |= CHK_WCHAR_CONV;
  /* U+1F600: UTF-8 F0 9F 98 80, UTF-16 D83D DE00. */
  const char utf8[] = "\xF0\x9F\x98\x80";
  mbstate_t st;
  memset(&st, 0, sizeof(st));
  wchar_t wc = 0;
  size_t used = mbrtowc(&wc, utf8, 4, &st);
  if (used != 4 || wc != 0xD83D || mbsinit(&st))
    fail_mask |= CHK_WCHAR_CONV;
  used = mbrtowc(&wc, utf8, 4, &st); /* pending low surrogate */
  if (used != 0 || wc != 0xDE00 || !mbsinit(&st))
    fail_mask |= CHK_WCHAR_CONV;

  memset(&st, 0, sizeof(st));
  char out[8] = {0};
  if (wcrtomb(out, 0xD83D, &st) != 0 || mbsinit(&st) ||
      wcrtomb(out, 0xDE00, &st) != 4 || memcmp(out, utf8, 4) != 0 ||
      !mbsinit(&st))
    fail_mask |= CHK_WCHAR_CONV;
  errno = 0;
  if (wcrtomb(out, 0xDE00, &st) != (size_t)-1 || errno != EILSEQ)
    fail_mask |= CHK_WCHAR_CONV;
  /* Invalid UTF-8: encoded surrogate and overlong form. */
  memset(&st, 0, sizeof(st));
  errno = 0;
  if (mbrtowc(&wc, "\xED\xA0\x80", 3, &st) != (size_t)-1 || errno != EILSEQ)
    fail_mask |= CHK_WCHAR_CONV;
  memset(&st, 0, sizeof(st));
  errno = 0;
  if (mbrtowc(&wc, "\xC0\x80", 2, &st) != (size_t)-1 || errno != EILSEQ)
    fail_mask |= CHK_WCHAR_CONV;
  /* Incomplete sequence: -2, then feed the remaining bytes. */
  memset(&st, 0, sizeof(st));
  if (mbrtowc(&wc, utf8, 2, &st) != (size_t)-2 ||
      mbrtowc(&wc, utf8 + 2, 2, &st) != 2 || wc != 0xD83D)
    fail_mask |= CHK_WCHAR_CONV;
  mbrtowc(&wc, NULL, 0, &st); /* reset */
  if (!mbsinit(&st))
    fail_mask |= CHK_WCHAR_CONV;

  wchar_t wide[8];
  const char *src = "a\xF0\x9F\x98\x80"
                    "b";
  memset(&st, 0, sizeof(st));
  size_t wn = mbsrtowcs(wide, &src, 8, &st);
  if (wn != 4 || wide[0] != L'a' || wide[1] != 0xD83D || wide[2] != 0xDE00 ||
      wide[3] != L'b')
    fail_mask |= CHK_WCHAR_CONV;
  char narrow[16] = {0};
  const wchar_t *wsrc = wide;
  memset(&st, 0, sizeof(st));
  if (wcsrtombs(narrow, &wsrc, sizeof(narrow), &st) != 6 ||
      memcmp(narrow, "a\xF0\x9F\x98\x80"
                     "b",
             7) != 0)
    fail_mask |= CHK_WCHAR_CONV;
  /* mbsrtowcs advanced src to NULL; mbstowcs needs the string
   * again (passing NULL wedged on device, probe48). */
  src = "a\xF0\x9F\x98\x80"
        "b";
  if (mbstowcs(wide, src, 8) != 4 || wcstombs(narrow, wide, sizeof(narrow)) != 6)
    fail_mask |= CHK_WCHAR_CONV;
  if (btowc('A') != L'A' || btowc(0xE3) != WEOF || wctob(L'A') != 'A' ||
      wctob(0x3042) != EOF)
    fail_mask |= CHK_WCHAR_CONV;
  if (MB_CUR_MAX != 4)
    fail_mask |= CHK_WCHAR_CONV;
}

static void check_wctype(void) {
  if (!iswalpha(L'A') || !iswalpha(0x3042) || iswalpha(L'1') ||
      !iswdigit(L'7') || !iswspace(L' ') || !iswupper(L'Z') ||
      !iswlower(L'z') || !iswxdigit(L'f'))
    fail_mask |= CHK_WCTYPE;
  if (towupper(L'a') != L'A' || towlower(L'A') != L'a')
    fail_mask |= CHK_WCTYPE;
  wctype_t alpha = wctype("alpha");
  if (alpha == 0 || !iswctype(0x3042, alpha) || iswctype(L'1', alpha) ||
      wctype("no-such-class") != 0)
    fail_mask |= CHK_WCTYPE;
}

static void check_wide_stdio(void) {
  static const wchar_t text[] = {L'A', 0x3042, 0xD83D, 0xDE00, L'\n', 0};
  FILE *f = fopen(scratch_a, "w");
  if (f == NULL) {
    fail_mask |= CHK_WIDE_STDIO;
    return;
  }
  if (fwide(f, 1) <= 0 || fputws(text, f) == EOF ||
      fputwc(L'Z', f) != L'Z' || fclose(f) != 0)
    fail_mask |= CHK_WIDE_STDIO;
  /* Read back as bytes: A + E3 81 82 + F0 9F 98 80 + \n + Z. */
  f = fopen(scratch_a, "r");
  char buf[16] = {0};
  if (f == NULL || fread(buf, 1, sizeof(buf) - 1, f) != 10 ||
      memcmp(buf, "A\xE3\x81\x82\xF0\x9F\x98\x80\nZ", 10) != 0)
    fail_mask |= CHK_WIDE_STDIO;
  if (f != NULL)
    fclose(f);
  /* Wide read: supplementary splits into high then low. */
  f = fopen(scratch_a, "r");
  if (f == NULL) {
    fail_mask |= CHK_WIDE_STDIO;
    return;
  }
  wchar_t line[16];
  /* fgetws stops after the newline; 'Z' is the next wide char
   * (measured on device, probe51: line[5] is the NUL). */
  if (fgetws(line, 16, f) == NULL || line[0] != L'A' || line[1] != 0x3042 ||
      line[2] != 0xD83D || line[3] != 0xDE00 || line[4] != L'\n' ||
      line[5] != 0)
    fail_mask |= CHK_WIDE_STDIO;
  if (fgetwc(f) != L'Z' || ungetwc(L'Q', f) != L'Q' || fgetwc(f) != L'Q')
    fail_mask |= CHK_WIDE_STDIO;
  fclose(f);
}

static void check_wide_printf(void) {
  wchar_t buf[64];
  static const wchar_t kana[] = {0x3042, 0x3044, 0};
  /* In a wide format, bare %s is wide. */
  int n = swprintf(buf, 64, L"%s=%d", kana, 42);
  if (n != 5 || buf[0] != 0x3042 || buf[1] != 0x3044 || buf[2] != L'=' ||
      buf[3] != L'4' || buf[4] != L'2' || buf[5] != 0)
    fail_mask |= CHK_WIDE_PRINTF;
  if (swprintf(buf, 3, L"abcdef") != -1 || buf[2] != 0)
    fail_mask |= CHK_WIDE_PRINTF;
  FILE *f = fopen(scratch_b, "w");
  if (f == NULL) {
    fail_mask |= CHK_WIDE_PRINTF;
    return;
  }
  n = fwprintf(f, L"w=%s", kana);
  if (n != 4 || fclose(f) != 0)
    fail_mask |= CHK_WIDE_PRINTF;
  f = fopen(scratch_b, "r");
  char narrow[16] = {0};
  if (f == NULL || fread(narrow, 1, sizeof(narrow) - 1, f) != 8 ||
      memcmp(narrow, "w=\xE3\x81\x82\xE3\x81\x84", 8) != 0)
    fail_mask |= CHK_WIDE_PRINTF;
  if (f != NULL)
    fclose(f);
}

static void check_stdio_os(void) {
  FILE *f = fopen(scratch_a, "w+");
  if (f == NULL) {
    fail_mask |= CHK_STDIO_OS;
    return;
  }
  char vbuf[64];
  if (setvbuf(f, vbuf, _IOFBF, sizeof(vbuf)) != 0)
    fail_mask |= CHK_STDIO_OS;
  flockfile(f);
  fprintf(f, "0123456789");
  funlockfile(f);
  if (fflush(f) != 0 || ftello(f) != 10 || fseeko(f, 3, SEEK_SET) != 0 ||
      fgetc(f) != '3')
    fail_mask |= CHK_STDIO_OS;
  fpos_t pos;
  if (fgetpos(f, &pos) != 0 || fseek(f, 0, SEEK_SET) != 0 ||
      fsetpos(f, &pos) != 0 || fgetc(f) != '4')
    fail_mask |= CHK_STDIO_OS;
  fclose(f);

  /* rename replaces an existing destination file. */
  f = fopen(scratch_b, "w");
  if (f == NULL || fputs("old", f) == EOF || fclose(f) != 0)
    fail_mask |= CHK_STDIO_OS;
  if (rename(scratch_a, scratch_b) != 0)
    fail_mask |= CHK_STDIO_OS;
  f = fopen(scratch_b, "r");
  char buf[16] = {0};
  if (f == NULL || fread(buf, 1, 10, f) != 10 ||
      memcmp(buf, "0123456789", 10) != 0)
    fail_mask |= CHK_STDIO_OS;
  if (f != NULL)
    fclose(f);
  if (remove(scratch_b) != 0)
    fail_mask |= CHK_STDIO_OS;
  errno = 0;
  if (remove(scratch_b) != -1 || errno != ENOENT)
    fail_mask |= CHK_STDIO_OS;

  /* freopen switches the stream to another path. */
  f = fopen(scratch_a, "w");
  if (f == NULL || freopen(scratch_b, "w", f) == NULL ||
      fputs("via-freopen", f) == EOF || fclose(f) != 0)
    fail_mask |= CHK_STDIO_OS;
  f = fopen(scratch_b, "r");
  memset(buf, 0, sizeof(buf));
  if (f == NULL || fread(buf, 1, 11, f) != 11 ||
      memcmp(buf, "via-freopen", 11) != 0)
    fail_mask |= CHK_STDIO_OS;
  if (f != NULL)
    fclose(f);
  remove(scratch_a);
  remove(scratch_b);

  /* tmpfile/tmpnam. */
  f = tmpfile();
  if (f == NULL || fputs("tmpdata", f) == EOF)
    fail_mask |= CHK_STDIO_OS;
  if (f != NULL) {
    rewind(f);
    memset(buf, 0, sizeof(buf));
    if (fread(buf, 1, 7, f) != 7 || memcmp(buf, "tmpdata", 7) != 0)
      fail_mask |= CHK_STDIO_OS;
    fclose(f);
  }
  char name[L_tmpnam];
  if (tmpnam(name) != name || name[0] == '\0' || strlen(name) >= L_tmpnam)
    fail_mask |= CHK_STDIO_OS;

  /* fdopen on a bad fd fails cleanly (full fdopen after stage L3
   * adds POSIX open). */
  errno = 0;
  if (fdopen(999, "r") != NULL || errno != EBADF)
    fail_mask |= CHK_STDIO_OS;
}

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;
  if (atexit(atexit_trailer) != 0)
    return 2;

  FILE *f = fopen(result_path, "w");
  if (f == NULL)
    return 2; /* cannot report; judged as FAIL (no result file) */
  fprintf(f, "LIBC-L2-LLVM BEGIN\n");
  fclose(f);

  check_printf();
  stage_line("check_printf");
  check_scanf();
  stage_line("check_scanf");
  check_strtod();
  stage_line("check_strtod");
  check_locale();
  stage_line("check_locale");
  check_time();
  stage_line("check_time");
  check_setjmp();
  stage_line("check_setjmp");
  check_signal();
  stage_line("check_signal");
  check_math();
  stage_line("check_math");
  check_wchar_conv();
  stage_line("check_wchar_conv");
  check_wctype();
  stage_line("check_wctype");
  check_wide_stdio();
  stage_line("check_wide_stdio");
  check_wide_printf();
  stage_line("check_wide_printf");
  check_stdio_os();
  stage_line("check_stdio_os");

  char line[96];
  snprintf(line, sizeof(line), "fail_mask_main=0x%x\n", fail_mask);
  if (append_line(line) != 0)
    fail_mask |= CHK_FILE;
  return fail_mask == 0 ? 0 : 1;
}
