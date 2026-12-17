/*===-- libc_l7_llvm.c - LLVM libc stage L7 check -----------------*- C -*-===*
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*
 *
 * Migration stage L7 self-check (design/libc-migration.md,
 * design/msvc.md): the MSVC CRT names (io.h/direct.h/process.h
 * plus the wince/msvc_compat.h surface), the L3 remainder
 * (getegid/lchown/_exit) and the judgement-call surface
 * (uuid, popen/pclose, system, getrandom, posix_memalign,
 * ftrylockfile, putc_unlocked/putchar_unlocked, wcsftime).
 * This closes the section 9.1 inventory: every public libc-min
 * symbol is provided by LLVM libc.  Linked against LLVM libc +
 * libm only (build-libc-l7-llvm.sh); libc-min is not linked.
 *
 * Semantics pinned here, all inherited from libc-min:
 *   * _snprintf/_vsnprintf keep MSVC truncation semantics
 *     (-1 and no NUL when the output does not fit)
 *   * _stat/_fstat use our struct stat layout, not MSVC's
 *   * case folding is ASCII-only (bytes >= 0x80 compare as
 *     themselves)
 *   * system(NULL) != 0 (mini-shell), system("echo hi") == 0,
 *     popen("echo hi") reads "hi", pclose(non-pipe) == -1/EINVAL
 *   * uuid generation is version 4 from the device CSPRNG
 *   * _timezone/_daylight/_tzname mirror the POSIX variables
 *     after _tzset
 *
 * The result file \Storage Card\RESULT-LIBC-L7-LLVM.TXT ends with
 *   LIBC-L7-LLVM DONE pass=<0|1> fail_mask=0x<hex>
 * written by the first-registered atexit handler.
 *===----------------------------------------------------------------------===*/

#include <direct.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <math.h>
#include <process.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <uuid/uuid.h>
#include <wchar.h>

static const char result_path[] = "\\Storage Card\\RESULT-LIBC-L7-LLVM.TXT";

enum {
  CHK_IO = 1u << 0,
  CHK_DIRECT = 1u << 1,
  CHK_STRING = 1u << 2,
  CHK_WCHAR = 1u << 3,
  CHK_STDLIB = 1u << 4,
  CHK_STDIO = 1u << 5,
  CHK_MATH = 1u << 6,
  CHK_TIME = 1u << 7,
  CHK_SETJMP = 1u << 8,
  CHK_JUDGEMENT = 1u << 9,
  CHK_UUID = 1u << 10,
};

static FILE *out;
static unsigned fail_mask;

static void check(unsigned bit, const char *name, int ok) {
  fprintf(out, "LIBC-L7 %s %s errno=%d\n", name, ok ? "ok" : "FAIL", errno);
  fflush(out);
  if (!ok)
    fail_mask |= bit;
}

static int check_io(void) {
  const char *path = "\\Storage Card\\LIBC-L7-IO.TMP";
  char buf[16];
  struct stat st;
  int fd = _open(path, _O_CREAT | _O_TRUNC | _O_RDWR | _O_BINARY, 0666);
  int ok = fd >= 0;
  ok = ok && _write(fd, "hello", 5) == 5;
  ok = ok && _tell(fd) == 5 && _telli64(fd) == 5;
  ok = ok && _filelength(fd) == 5 && _filelengthi64(fd) == 5;
  ok = ok && _eof(fd) == 1;
  ok = ok && _lseek(fd, 0, SEEK_SET) == 0 && _eof(fd) == 0;
  ok = ok && _read(fd, buf, 5) == 5 && memcmp(buf, "hello", 5) == 0;
  ok = ok && _isatty(fd) == 0;
  ok = ok && _setmode(fd, _O_TEXT) == _O_BINARY;
  ok = ok && _fstat(fd, &st) == 0 && st.st_size == 5;
  int fd2 = _dup(fd);
  ok = ok && fd2 >= 0 && fd2 != fd;
  ok = ok && _dup2(fd, fd2) == fd2;
  ok = ok && _chsize(fd, 3) == 0 && _filelength(fd) == 3;
  ok = ok && _close(fd2) == 0 && _close(fd) == 0;
  ok = ok && _access(path, 0) == 0;
  ok = ok && _stat(path, &st) == 0 && st.st_size == 3;
  /* _wopen with backslash separators, MSVC style. */
  int wfd = _wopen(L"\\Storage Card\\LIBC-L7-IO.TMP", _O_RDONLY | _O_BINARY);
  ok = ok && wfd >= 0 && _read(wfd, buf, 3) == 3 &&
       memcmp(buf, "hel", 3) == 0 && _close(wfd) == 0;
  ok = ok && _unlink(path) == 0;
  ok = ok && _access(path, 0) != 0;
  return ok;
}

static int check_direct(void) {
  char cwd[256];
  int ok = _mkdir("\\Storage Card\\LIBC-L7-DIR") == 0;
  ok = ok && _chdir("\\Storage Card\\LIBC-L7-DIR") == 0;
  ok = ok && _getcwd(cwd, sizeof cwd) != NULL &&
       strstr(cwd, "LIBC-L7-DIR") != NULL;
  ok = ok && _chdir("\\Storage Card") == 0;
  ok = ok && _rmdir("\\Storage Card\\LIBC-L7-DIR") == 0;
  ok = ok && _getdrive() == 0;
  errno = 0;
  ok = ok && _chdrive(3) == -1 && errno == EINVAL;
  ok = ok && _getpid() > 0 && _getpid() == (int)getpid();
  return ok;
}

static int check_string(void) {
  char buf[64];
  strcpy(buf, "AbC");
  int ok = _stricmp("abc", "ABC") == 0 && _stricmp("abc", "abd") < 0;
  ok = ok && _strnicmp("abcd", "ABCE", 3) == 0;
  ok = ok && strcasecmp("aBc", "AbC") == 0;
  ok = ok && strncasecmp("abcd", "ABCE", 3) == 0;
  ok = ok && _memicmp("aBc", "AbC", 3) == 0;
  /* ASCII folding only: 0xC4/0xE4 (A-umlaut pair in Latin-1)
   * must NOT fold together. */
  ok = ok && _stricmp("\xc4", "\xe4") != 0;
  char *dup = _strdup("dup");
  ok = ok && dup != NULL && strcmp(dup, "dup") == 0;
  free(dup);
  ok = ok && strcmp(_strlwr(buf), "abc") == 0;
  ok = ok && strcmp(_strupr(buf), "ABC") == 0;
  ok = ok && strcmp(_strrev(buf), "CBA") == 0;
  return ok;
}

static int check_wchar(void) {
  wchar_t buf[64];
  struct tm tmv;
  wchar_t *dup = _wcsdup(L"WinCE");
  int ok = dup != NULL && _wcsicmp(dup, L"wince") == 0;
  ok = ok && _wcsnicmp(L"abcd", L"ABCE", 3) == 0;
  free(dup);
  wcscpy(buf, L"AbC");
  ok = ok && wcscmp(_wcslwr(buf), L"abc") == 0;
  ok = ok && wcscmp(_wcsupr(buf), L"ABC") == 0;
  memset(&tmv, 0, sizeof tmv);
  tmv.tm_year = 2026 - 1900;
  tmv.tm_mon = 11;
  tmv.tm_mday = 13;
  tmv.tm_hour = 8;
  tmv.tm_min = 30;
  tmv.tm_sec = 5;
  size_t n = wcsftime(buf, sizeof buf / sizeof buf[0], L"%Y-%m-%d %H:%M:%S",
                      &tmv);
  ok = ok && n == 19 && wcscmp(buf, L"2026-12-13 08:30:05") == 0;
  /* Does not fit including the NUL: 0, like strftime. */
  ok = ok && wcsftime(buf, 10, L"%Y-%m-%d %H:%M:%S", &tmv) == 0;
  return ok;
}

static int check_stdlib(void) {
  char num[64];
  char drive[_MAX_DRIVE], dir[_MAX_DIR], fname[_MAX_FNAME], ext[_MAX_EXT];
  char made[_MAX_PATH];
  char full[_MAX_PATH];
  int ok = strcmp(_itoa(-123, num, 10), "-123") == 0;
  ok = ok && strcmp(_itoa(255, num, 16), "ff") == 0;
  ok = ok && strcmp(_itoa(-1, num, 16), "ffffffff") == 0;
  ok = ok && strcmp(_ltoa(-123456L, num, 10), "-123456") == 0;
  ok = ok && strcmp(_ultoa(4000000000UL, num, 10), "4000000000") == 0;
  ok = ok && strcmp(_i64toa(-5000000000LL, num, 10), "-5000000000") == 0;
  ok = ok && strcmp(_ui64toa(18446744073709551615ULL, num, 10),
                    "18446744073709551615") == 0;
  ok = ok && _atoi64("5000000000") == 5000000000LL;
  char *end = NULL;
  ok = ok && _strtoi64("0x2a!", &end, 0) == 42 && end != NULL && *end == '!';
  ok = ok && _strtoui64("18446744073709551615", NULL, 10) ==
                 18446744073709551615ULL;
  ok = ok && _byteswap_ushort(0x0102) == 0x0201;
  ok = ok && _byteswap_ulong(0x01020304UL) == 0x04030201UL;
  ok = ok && _byteswap_uint64(0x0102030405060708ULL) ==
                 0x0807060504030201ULL;
  _splitpath("C:\\Storage Card\\dir\\file.txt", drive, dir, fname, ext);
  _makepath(made, drive, dir, fname, ext);
  ok = ok && strcmp(drive, "C:") == 0 && strcmp(fname, "file") == 0 &&
       strcmp(ext, ".txt") == 0;
  ok = ok && strcmp(made, "C:\\Storage Card\\dir\\file.txt") == 0;
  ok = ok && _fullpath(full, "a/../b.txt", sizeof full) != NULL &&
       strstr(full, "/b.txt") != NULL && strstr(full, "..") == NULL;
  ok = ok && _fullpath(full, "\\Storage Card\\x.txt", sizeof full) != NULL &&
       strcmp(full, "/Storage Card/x.txt") == 0;
  return ok;
}

static int vsnprintf_trunc(char *buf, size_t n, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int rc = _vsnprintf(buf, n, fmt, ap);
  va_end(ap);
  return rc;
}

static int check_stdio(void) {
  char small[4];
  /* MSVC: -1 and no NUL; buffer holds the first count bytes. */
  int ok = _snprintf(small, sizeof small, "abcdef") == -1 &&
           memcmp(small, "abcd", 4) == 0;
  ok = ok && vsnprintf_trunc(small, sizeof small, "%s", "abcdef") == -1 &&
       memcmp(small, "abcd", 4) == 0;
  /* Exactly fits without NUL room is still truncation. */
  ok = ok && _snprintf(small, sizeof small, "abcd") == -1 &&
       memcmp(small, "abcd", 4) == 0;
  ok = ok && _snprintf(small, sizeof small, "ab") == 2 &&
       strcmp(small, "ab") == 0;
  ok = ok && _snprintf(small, 0, "ab") == -1;
  ok = ok && _fileno(out) >= 0 && _fileno(out) == fileno(out);
  /* Unlocked writes go through the same FILE. */
  ok = ok && ftrylockfile(out) == 0;
  ok = ok && putc_unlocked('x', out) == 'x';
  funlockfile(out);
  fprintf(out, "\n");
  ok = ok && putchar_unlocked('y') == 'y';
  return ok;
}

static int check_math(void) {
  double nan_v = 0.0 / 0.0;
  double inf_v = 1.0 / 0.0;
  int ok = _finite(1.0) == 1 && _finite(inf_v) == 0 && _finite(nan_v) == 0;
  ok = ok && _isnan(nan_v) == 1 && _isnan(1.0) == 0;
  ok = ok && _fpclass(1.0) == _FPCLASS_PN;
  ok = ok && _fpclass(-1.0) == _FPCLASS_NN;
  ok = ok && _fpclass(0.0) == _FPCLASS_PZ;
  ok = ok && _fpclass(-0.0) == _FPCLASS_NZ;
  ok = ok && _fpclass(inf_v) == _FPCLASS_PINF;
  ok = ok && _fpclass(-inf_v) == _FPCLASS_NINF;
  ok = ok && (_fpclass(nan_v) == _FPCLASS_QNAN ||
              _fpclass(nan_v) == _FPCLASS_SNAN);
  ok = ok && _hypot(3.0, 4.0) == 5.0;
  ok = ok && _copysign(2.0, -1.0) == -2.0;
  ok = ok && _chgsign(2.0) == -2.0 && _chgsign(-2.0) == 2.0;
  ok = ok && _scalb(1.5, 4) == 24.0;
  ok = ok && _logb(8.0) == 3.0;
  ok = ok && _nextafter(1.0, 2.0) > 1.0 && _nextafter(1.0, 0.0) < 1.0;
  return ok;
}

static int check_time(void) {
  char date[16], tim[16];
  int ok = setenv("TZ", "JST-9", 1) == 0;
  _tzset();
  ok = ok && _timezone == -9 * 3600 && timezone == _timezone;
  ok = ok && _daylight == 0 && daylight == _daylight;
  ok = ok && strcmp(_tzname[0], "JST") == 0 &&
       strcmp(tzname[0], _tzname[0]) == 0;
  ok = ok && strlen(_strdate(date)) == 8 && date[2] == '/' && date[5] == '/';
  ok = ok && strlen(_strtime(tim)) == 8 && tim[2] == ':' && tim[5] == ':';
  fprintf(out, "LIBC-L7 date=%s time=%s tzname=%s\n", date, tim, _tzname[0]);
  unsetenv("TZ");
  _tzset();
  return ok;
}

static int check_setjmp(void) {
  jmp_buf env;
  volatile int stage = 0;
  int v = _setjmp(env);
  if (v == 0) {
    stage = 1;
    _longjmp(env, 42);
    return 0; /* not reached */
  }
  return v == 42 && stage == 1;
}

static int check_judgement(void) {
  unsigned char rnd[32];
  void *aligned = NULL;
  int ok = system(NULL) != 0;
  ok = ok && system("echo hi") == 0;
  {
    FILE *pipe = popen("echo hi", "r");
    char pbuf[16] = {0};
    ok = ok && pipe != NULL &&
         fread(pbuf, 1, sizeof(pbuf) - 1, pipe) > 0 &&
         strstr(pbuf, "hi") != NULL && pclose(pipe) == 0;
  }
  errno = 0;
  ok = ok && pclose(out) == -1 && errno == EINVAL;
  ok = ok && getrandom(rnd, sizeof rnd, 0) == (ssize_t)sizeof rnd;
  ok = ok && getrandom(rnd, sizeof rnd, GRND_NONBLOCK) ==
                 (ssize_t)sizeof rnd;
  errno = 0;
  ok = ok && getrandom(rnd, sizeof rnd, 0x40) == -1 && errno == EINVAL;
  ok = ok && posix_memalign(&aligned, 64, 100) == 0 && aligned != NULL &&
       ((unsigned long)aligned & 63) == 0;
  free(aligned);
  ok = ok && posix_memalign(&aligned, 3, 100) == EINVAL;
  ok = ok && getegid() == 0 && getgid() == 0;
  const char *path = "\\Storage Card\\LIBC-L7-CHOWN.TMP";
  int fd = _open(path, _O_CREAT | _O_TRUNC | _O_RDWR, 0666);
  ok = ok && fd >= 0 && _close(fd) == 0;
  ok = ok && lchown(path, 0, 0) == 0 && lchown(path, (uid_t)-1, (gid_t)-1) == 0;
  errno = 0;
  ok = ok && lchown(path, 1, 0) == -1 && errno == EPERM;
  ok = ok && _unlink(path) == 0;
  /* _exit is link-checked only; calling it would end the sample. */
  ok = ok && (void *)_exit != NULL;
  return ok;
}

static int check_uuid(void) {
  uuid_t u, v, w;
  char text[37], upper[37];
  int ok = uuid_generate_time_safe(u) == 0;
  ok = ok && (u[6] & 0xf0) == 0x40 && (u[8] & 0xc0) == 0x80;
  ok = ok && !uuid_is_null(u);
  uuid_unparse(u, text);
  ok = ok && strlen(text) == 36 && text[8] == '-' && text[13] == '-' &&
       text[14] == '4';
  ok = ok && uuid_parse(text, v) == 0 && uuid_compare(u, v) == 0;
  uuid_unparse_upper(u, upper);
  ok = ok && uuid_parse(upper, w) == 0 && uuid_compare(u, w) == 0;
  uuid_copy(w, u);
  ok = ok && uuid_compare(u, w) == 0;
  uuid_clear(w);
  ok = ok && uuid_is_null(w);
  ok = ok && uuid_parse("not-a-uuid", w) == -1;
  ok = ok && uuid_parse("01234567-89ab-cdef-0123-456789abcdeg", w) == -1;
  uuid_generate(v);
  uuid_generate_random(w);
  ok = ok && (v[6] & 0xf0) == 0x40 && (w[6] & 0xf0) == 0x40;
  uuid_generate_time(v);
  ok = ok && (v[6] & 0xf0) == 0x40;
  fprintf(out, "LIBC-L7 uuid=%s\n", text);
  return ok;
}

static void finish(void) {
  fprintf(out, "LIBC-L7-LLVM DONE pass=%d fail_mask=0x%x\n",
          fail_mask == 0 ? 1 : 0, fail_mask);
  fclose(out);
}

int main(void) {
  out = fopen(result_path, "w");
  if (!out)
    return 1;
  atexit(finish);
  check(CHK_IO, "io-names", check_io());
  check(CHK_DIRECT, "direct-process", check_direct());
  check(CHK_STRING, "string-names", check_string());
  check(CHK_WCHAR, "wchar-names", check_wchar());
  check(CHK_STDLIB, "stdlib-names", check_stdlib());
  check(CHK_STDIO, "stdio-names", check_stdio());
  check(CHK_MATH, "math-names", check_math());
  check(CHK_TIME, "time-names", check_time());
  check(CHK_SETJMP, "setjmp-names", check_setjmp());
  check(CHK_JUDGEMENT, "judgement", check_judgement());
  check(CHK_UUID, "uuid", check_uuid());
  return fail_mask == 0 ? 0 : 1;
}
