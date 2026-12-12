/*===-- stdlib.c - environment table, strtol family, abs -----------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * WinCE has no environment block, so the table starts empty and
 * setenv/getenv are self-contained (next-stage.md 2.2). Entries are
 * malloc'd "NAME=value" strings; environ always points at a
 * NULL-terminated array.
 *
 *===----------------------------------------------------------------------===*/

#include "libc_internal.h"

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

static char *empty_environ[] = {NULL};
char **environ = empty_environ;
static size_t environ_count;
static size_t environ_cap;

static int name_len(const char *name, size_t *len_out) {
  if (name == NULL || name[0] == '\0')
    return -1;
  size_t n = 0;
  while (name[n] != '\0' && name[n] != '=')
    ++n;
  if (name[n] == '=')
    return -1;
  *len_out = n;
  return 0;
}

static int find_env(const char *name, size_t nlen) {
  for (size_t i = 0; i < environ_count; ++i)
    if (strncmp(environ[i], name, nlen) == 0 && environ[i][nlen] == '=')
      return (int)i;
  return -1;
}

char *getenv(const char *name) {
  size_t nlen;
  if (name_len(name, &nlen) != 0)
    return NULL;
  int idx = find_env(name, nlen);
  return idx < 0 ? NULL : environ[idx] + nlen + 1;
}

int setenv(const char *name, const char *value, int overwrite) {
  size_t nlen;
  if (name_len(name, &nlen) != 0 || value == NULL) {
    errno = EINVAL;
    return -1;
  }
  int idx = find_env(name, nlen);
  if (idx >= 0 && !overwrite)
    return 0;
  size_t vlen = strlen(value);
  char *entry = (char *)malloc(nlen + 1 + vlen + 1);
  if (entry == NULL) {
    errno = ENOMEM;
    return -1;
  }
  memcpy(entry, name, nlen);
  entry[nlen] = '=';
  memcpy(entry + nlen + 1, value, vlen + 1);
  if (idx >= 0) {
    free(environ[idx]);
    environ[idx] = entry;
    return 0;
  }
  if (environ_count + 2 > environ_cap) {
    size_t new_cap = environ_cap != 0 ? environ_cap * 2 : 16;
    char **fresh = (char **)malloc(new_cap * sizeof(char *));
    if (fresh == NULL) {
      free(entry);
      errno = ENOMEM;
      return -1;
    }
    memcpy(fresh, environ, environ_count * sizeof(char *));
    if (environ != empty_environ)
      free(environ);
    environ = fresh;
    environ_cap = new_cap;
  }
  environ[environ_count++] = entry;
  environ[environ_count] = NULL;
  return 0;
}

int unsetenv(const char *name) {
  size_t nlen;
  if (name_len(name, &nlen) != 0) {
    errno = EINVAL;
    return -1;
  }
  int idx = find_env(name, nlen);
  if (idx >= 0) {
    free(environ[idx]);
    for (size_t i = (size_t)idx; i < environ_count; ++i)
      environ[i] = environ[i + 1];
    --environ_count;
  }
  return 0;
}

/* --- numeric conversion --- */

static unsigned long long strtoull_impl(const char *str, char **endptr,
                                        int base, int *neg_out) {
  const unsigned char *s = (const unsigned char *)str;
  while (isspace(*s))
    ++s;
  int neg = 0;
  if (*s == '+' || *s == '-') {
    neg = (*s == '-');
    ++s;
  }
  if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
    base = 16;
    s += 2;
  } else if (base == 0) {
    base = (s[0] == '0') ? 8 : 10;
  }
  unsigned long long value = 0;
  int any = 0, overflow = 0;
  for (;; ++s) {
    int digit;
    if (*s >= '0' && *s <= '9')
      digit = *s - '0';
    else if (*s >= 'a' && *s <= 'z')
      digit = *s - 'a' + 10;
    else if (*s >= 'A' && *s <= 'Z')
      digit = *s - 'A' + 10;
    else
      break;
    if (digit >= base)
      break;
    any = 1;
    if (value > (ULLONG_MAX - (unsigned)digit) / (unsigned)base)
      overflow = 1;
    else
      value = value * (unsigned)base + (unsigned)digit;
  }
  if (endptr != NULL)
    *endptr = (char *)(any ? s : (const unsigned char *)str);
  if (overflow) {
    errno = ERANGE;
    value = ULLONG_MAX;
  }
  *neg_out = neg;
  return value;
}

unsigned long long strtoull(const char *restrict str, char **restrict endptr,
                            int base) {
  int neg;
  unsigned long long v = strtoull_impl(str, endptr, base, &neg);
  return neg ? (unsigned long long)(-(long long)v) : v;
}

long long strtoll(const char *restrict str, char **restrict endptr, int base) {
  int neg;
  unsigned long long v = strtoull_impl(str, endptr, base, &neg);
  if (!neg && v > (unsigned long long)LLONG_MAX) {
    errno = ERANGE;
    return LLONG_MAX;
  }
  if (neg && v > (unsigned long long)LLONG_MAX + 1u) {
    errno = ERANGE;
    return LLONG_MIN;
  }
  return neg ? -(long long)(v - 1u) - 1 : (long long)v;
}

long strtol(const char *restrict str, char **restrict endptr, int base) {
  long long v = strtoll(str, endptr, base);
  if (v > LONG_MAX) {
    errno = ERANGE;
    return LONG_MAX;
  }
  if (v < LONG_MIN) {
    errno = ERANGE;
    return LONG_MIN;
  }
  return (long)v;
}

unsigned long strtoul(const char *restrict str, char **restrict endptr,
                      int base) {
  unsigned long long v = strtoull(str, endptr, base);
  if (v > ULONG_MAX) {
    errno = ERANGE;
    return ULONG_MAX;
  }
  return (unsigned long)v;
}

int atoi(const char *str) { return (int)strtol(str, NULL, 10); }
long atol(const char *str) { return strtol(str, NULL, 10); }
int abs(int j) { return j < 0 ? -j : j; }
long labs(long j) { return j < 0 ? -j : j; }
long long llabs(long long j) { return j < 0 ? -j : j; }

div_t div(int numer, int denom) {
  div_t r = {numer / denom, numer % denom};
  return r;
}
ldiv_t ldiv(long numer, long denom) {
  ldiv_t r = {numer / denom, numer % denom};
  return r;
}
lldiv_t lldiv(long long numer, long long denom) {
  lldiv_t r = {numer / denom, numer % denom};
  return r;
}

long long atoll(const char *str) { return strtoll(str, NULL, 10); }
float strtof(const char *restrict str, char **restrict endptr) {
  return (float)strtod(str, endptr);
}
long double strtold(const char *restrict str, char **restrict endptr) {
  return strtod(str, endptr);
}
double atof(const char *str) { return strtod(str, NULL); }

int system(const char *command) {
  if (!command)
    return 0; /* no command processor */
  errno = ENOSYS;
  return -1;
}

/* qsort: introsort-flavoured quicksort with insertion sort for small
 * runs; median-of-three pivot, recursion only into the smaller side
 * so stack depth stays O(log n). */
static void swap_bytes(char *a, char *b, size_t size) {
  for (size_t i = 0; i < size; i++) {
    char t = a[i];
    a[i] = b[i];
    b[i] = t;
  }
}
typedef int (*cmp_fn)(const void *, const void *);
static void insertion_sort(char *base, size_t n, size_t size, cmp_fn cmp) {
  for (size_t i = 1; i < n; i++)
    for (size_t j = i; j > 0 && cmp(base + (j - 1) * size, base + j * size) > 0;
         j--)
      swap_bytes(base + (j - 1) * size, base + j * size, size);
}
static void quick_sort(char *base, size_t n, size_t size, cmp_fn cmp) {
  while (n > 16) {
    char *lo = base, *mid = base + (n / 2) * size, *hi = base + (n - 1) * size;
    if (cmp(mid, lo) < 0)
      swap_bytes(mid, lo, size);
    if (cmp(hi, mid) < 0)
      swap_bytes(hi, mid, size);
    if (cmp(mid, lo) < 0)
      swap_bytes(mid, lo, size);
    /* mid is the median; stash it at hi-1 as pivot. */
    swap_bytes(mid, hi - size, size);
    char *pivot = hi - size;
    size_t i = 1, j = n - 2;
    for (;;) {
      while (cmp(base + i * size, pivot) < 0)
        i++;
      while (cmp(base + j * size, pivot) > 0)
        j--;
      if (i > j)
        break;
      swap_bytes(base + i * size, base + j * size, size);
      i++;
      if (j == 0)
        break;
      j--;
    }
    swap_bytes(base + i * size, pivot, size);
    /* Recurse into the smaller side, loop on the larger. */
    size_t left_n = i, right_n = n - i - 1;
    if (left_n < right_n) {
      quick_sort(base, left_n, size, cmp);
      base = base + (i + 1) * size;
      n = right_n;
    } else {
      quick_sort(base + (i + 1) * size, right_n, size, cmp);
      n = left_n;
    }
  }
  insertion_sort(base, n, size, cmp);
}
void qsort(void *base, size_t nmemb, size_t size, cmp_fn compar) {
  if (!base || nmemb < 2 || size == 0)
    return;
  quick_sort((char *)base, nmemb, size, compar);
}

void *bsearch(const void *key, const void *base, size_t nmemb, size_t size,
              cmp_fn compar) {
  const char *b = (const char *)base;
  size_t lo = 0, hi = nmemb;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    int c = compar(key, b + mid * size);
    if (c == 0)
      return (void *)(b + mid * size);
    if (c < 0)
      hi = mid;
    else
      lo = mid + 1;
  }
  return NULL;
}

int mkstemp(char *templ) {
  if (templ == NULL) {
    errno = EINVAL;
    return -1;
  }
  size_t len = strlen(templ);
  if (len < 6 || strcmp(templ + len - 6, "XXXXXX") != 0) {
    errno = EINVAL;
    return -1;
  }
  static const char letters[] =
      "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  for (int attempt = 0; attempt < 100; ++attempt) {
    unsigned int r = 0;
    if (rand_s(&r) != 0)
      r = (unsigned int)rand();
    for (int i = 0; i < 6; ++i) {
      templ[len - 6 + i] = letters[r % 62];
      r /= 62;
      if (r == 0 && rand_s(&r) != 0)
        r = (unsigned int)rand();
    }
    int fd = open(templ, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd >= 0)
      return fd;
    if (errno != EEXIST)
      return -1;
  }
  errno = EEXIST;
  return -1;
}

/* --- Entropy (sys/random.h) ---
 * rand_s is the device CSPRNG entry point (coredll @2655); each
 * call yields 32 fresh bits.  There is no fallback: if rand_s
 * fails, entropy is unavailable and callers must hear about it
 * (silently substituting rand() would weaken hash seeds and keys
 * without any signal). */
static int fill_random(unsigned char *buf, size_t len) {
  while (len > 0) {
    unsigned int r = 0;
    if (rand_s(&r) != 0)
      return -1;
    size_t chunk = len < sizeof(r) ? len : sizeof(r);
    memcpy(buf, &r, chunk);
    buf += chunk;
    len -= chunk;
  }
  return 0;
}

int getentropy(void *buf, size_t buflen) {
  if (buf == NULL) {
    errno = EFAULT;
    return -1;
  }
  if (buflen > 256) {
    errno = EIO;
    return -1;
  }
  if (fill_random((unsigned char *)buf, buflen) != 0) {
    errno = EIO;
    return -1;
  }
  return 0;
}

ssize_t getrandom(void *buf, size_t buflen, unsigned int flags) {
  if (flags & ~(unsigned int)(0x0001 /*GRND_NONBLOCK*/ | 0x0002 /*GRND_RANDOM*/ |
                              0x0004 /*GRND_INSECURE*/)) {
    errno = EINVAL;
    return -1;
  }
  if (buf == NULL && buflen > 0) {
    errno = EFAULT;
    return -1;
  }
  if (fill_random((unsigned char *)buf, buflen) != 0) {
    errno = EIO;
    return -1;
  }
  return (ssize_t)buflen;
}

/* --- UUIDs (uuid/uuid.h): version 4 from getentropy --- */

typedef unsigned char uuid_t[16];

int uuid_generate_time_safe(uuid_t out) {
  if (getentropy(out, 16) != 0) {
    memset(out, 0, 16);
    return -1;
  }
  out[6] = (unsigned char)((out[6] & 0x0f) | 0x40); /* version 4 */
  out[8] = (unsigned char)((out[8] & 0x3f) | 0x80); /* variant 10xx */
  return 0;
}

void uuid_generate(uuid_t out) { (void)uuid_generate_time_safe(out); }
void uuid_generate_random(uuid_t out) { (void)uuid_generate_time_safe(out); }
void uuid_generate_time(uuid_t out) { (void)uuid_generate_time_safe(out); }

void uuid_clear(uuid_t uu) { memset(uu, 0, 16); }

int uuid_is_null(const uuid_t uu) {
  for (int i = 0; i < 16; ++i)
    if (uu[i] != 0)
      return 0;
  return 1;
}

int uuid_compare(const uuid_t uu1, const uuid_t uu2) {
  return memcmp(uu1, uu2, 16);
}

void uuid_copy(uuid_t dst, const uuid_t src) { memcpy(dst, src, 16); }

static void uuid_unparse_case(const uuid_t uu, char *out, int upper) {
  static const char lo[] = "0123456789abcdef";
  static const char hi[] = "0123456789ABCDEF";
  const char *digits = upper ? hi : lo;
  int pos = 0;
  for (int i = 0; i < 16; ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10)
      out[pos++] = '-';
    out[pos++] = digits[uu[i] >> 4];
    out[pos++] = digits[uu[i] & 0x0f];
  }
  out[pos] = '\0';
}

void uuid_unparse(const uuid_t uu, char *out) {
  uuid_unparse_case(uu, out, 0);
}
void uuid_unparse_lower(const uuid_t uu, char *out) {
  uuid_unparse_case(uu, out, 0);
}
void uuid_unparse_upper(const uuid_t uu, char *out) {
  uuid_unparse_case(uu, out, 1);
}

int uuid_parse(const char *in, uuid_t uu) {
  if (in == NULL || strlen(in) != 36)
    return -1;
  int byte = 0;
  for (int i = 0; i < 36;) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (in[i] != '-')
        return -1;
      ++i;
      continue;
    }
    int hi = -1, lo = -1;
    for (int k = 0; k < 2; ++k) {
      char c = in[i + k];
      int v;
      if (c >= '0' && c <= '9')
        v = c - '0';
      else if (c >= 'a' && c <= 'f')
        v = c - 'a' + 10;
      else if (c >= 'A' && c <= 'F')
        v = c - 'A' + 10;
      else
        return -1;
      if (k == 0)
        hi = v;
      else
        lo = v;
    }
    uu[byte++] = (unsigned char)((hi << 4) | lo);
    i += 2;
  }
  return byte == 16 ? 0 : -1;
}

/* --- MSVC CRT names (design/msvc.md) --- */

static char *u64_to_str(unsigned long long value, char *buf, int radix,
                        int negative) {
  static const char digits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
  char rev[66];
  int n = 0;
  if (radix < 2 || radix > 36) {
    buf[0] = 0;
    return buf;
  }
  if (value == 0)
    rev[n++] = '0';
  while (value != 0) {
    rev[n++] = digits[value % (unsigned)radix];
    value /= (unsigned)radix;
  }
  char *out = buf;
  if (negative)
    *out++ = '-';
  while (n > 0)
    *out++ = rev[--n];
  *out = 0;
  return buf;
}

char *_itoa(int value, char *buf, int radix) {
  /* MSVC: the sign is only honoured for radix 10. */
  if (radix == 10 && value < 0)
    return u64_to_str((unsigned long long)(-(long long)value), buf, radix, 1);
  return u64_to_str((unsigned int)value, buf, radix, 0);
}

char *_ltoa(long value, char *buf, int radix) {
  if (radix == 10 && value < 0)
    return u64_to_str((unsigned long long)(-(long long)value), buf, radix, 1);
  return u64_to_str((unsigned long)value, buf, radix, 0);
}

char *_ultoa(unsigned long value, char *buf, int radix) {
  return u64_to_str(value, buf, radix, 0);
}

char *_i64toa(long long value, char *buf, int radix) {
  if (radix == 10 && value < 0)
    return u64_to_str(0ULL - (unsigned long long)value, buf, radix, 1);
  return u64_to_str((unsigned long long)value, buf, radix, 0);
}

char *_ui64toa(unsigned long long value, char *buf, int radix) {
  return u64_to_str(value, buf, radix, 0);
}

long long _atoi64(const char *str) { return strtoll(str, NULL, 10); }

long long _strtoi64(const char *str, char **endptr, int base) {
  return strtoll(str, endptr, base);
}

unsigned long long _strtoui64(const char *str, char **endptr, int base) {
  return strtoull(str, endptr, base);
}

unsigned short _byteswap_ushort(unsigned short value) {
  return (unsigned short)((value >> 8) | (value << 8));
}

unsigned long _byteswap_ulong(unsigned long value) {
  unsigned int v = (unsigned int)value;
  return ((v >> 24) & 0xffu) | ((v >> 8) & 0xff00u) |
         ((v << 8) & 0xff0000u) | ((v << 24) & 0xff000000u);
}

unsigned long long _byteswap_uint64(unsigned long long value) {
  unsigned long lo = _byteswap_ulong((unsigned long)value);
  unsigned long hi = _byteswap_ulong((unsigned long)(value >> 32));
  return ((unsigned long long)lo << 32) | hi;
}

/* _splitpath/_makepath: pure string surgery.  WinCE has no drive
 * letters; a leading "X:" is still recognised and reported as the
 * drive so desktop-style paths round-trip.  Separators are '/' and
 * '\\'.  Any output pointer may be NULL.  Buffer sizes are the
 * caller's problem, exactly as in MSVC (_MAX_DRIVE etc. in
 * stdlib.h). */
void _splitpath(const char *path, char *drive, char *dir, char *fname,
                char *ext) {
  const char *p = path;
  if (drive)
    drive[0] = 0;
  if (p[0] && p[1] == ':') {
    if (drive) {
      drive[0] = p[0];
      drive[1] = ':';
      drive[2] = 0;
    }
    p += 2;
  }
  const char *slash = NULL;
  const char *dot = NULL;
  for (const char *q = p; *q; q++) {
    if (*q == '/' || *q == '\\') {
      slash = q;
      dot = NULL;
    } else if (*q == '.') {
      dot = q;
    }
  }
  const char *base = slash ? slash + 1 : p;
  if (dir) {
    size_t n = slash ? (size_t)(slash + 1 - p) : 0;
    memcpy(dir, p, n);
    dir[n] = 0;
  }
  if (fname) {
    size_t n = dot ? (size_t)(dot - base) : strlen(base);
    memcpy(fname, base, n);
    fname[n] = 0;
  }
  if (ext) {
    if (dot)
      strcpy(ext, dot);
    else
      ext[0] = 0;
  }
}

void _makepath(char *path, const char *drive, const char *dir,
               const char *fname, const char *ext) {
  char *out = path;
  if (drive && drive[0]) {
    *out++ = drive[0];
    *out++ = ':';
  }
  if (dir && dir[0]) {
    size_t n = strlen(dir);
    memcpy(out, dir, n);
    out += n;
    if (out[-1] != '/' && out[-1] != '\\')
      *out++ = '\\';
  }
  if (fname && fname[0]) {
    size_t n = strlen(fname);
    memcpy(out, fname, n);
    out += n;
  }
  if (ext && ext[0]) {
    if (ext[0] != '.')
      *out++ = '.';
    strcpy(out, ext);
  } else {
    *out = 0;
  }
}

/* _fullpath: resolve against the emulated cwd (src/file.c).
 * Backslashes are normalised to '/'.  ".." and "." components are
 * collapsed textually; the path need not exist (MSVC semantics).
 * Returns NULL on overflow of maxlen. */
char *_fullpath(char *abs_path, const char *rel_path, size_t maxlen) {
  if (rel_path == NULL || rel_path[0] == 0)
    rel_path = ".";
  char joined[1024];
  size_t jlen = 0;
  int absolute = rel_path[0] == '/' || rel_path[0] == '\\' ||
                 (rel_path[0] && rel_path[1] == ':');
  if (!absolute) {
    char cwd[512];
    if (getcwd(cwd, sizeof cwd) == NULL)
      return NULL;
    size_t n = strlen(cwd);
    if (n + 1 >= sizeof joined)
      return NULL;
    memcpy(joined, cwd, n);
    jlen = n;
    if (jlen == 0 || joined[jlen - 1] != '/')
      joined[jlen++] = '/';
  }
  size_t rlen = strlen(rel_path);
  if (jlen + rlen + 1 > sizeof joined)
    return NULL;
  memcpy(joined + jlen, rel_path, rlen + 1);
  for (char *p = joined; *p; p++)
    if (*p == '\\')
      *p = '/';

  /* Collapse components in place into a second buffer. */
  char out[1024];
  size_t olen = 0;
  out[0] = 0;
  const char *p = joined;
  if (p[0] && p[1] == ':')
    p += 2; /* drop drive; CE paths have none */
  while (*p) {
    while (*p == '/')
      p++;
    if (!*p)
      break;
    const char *start = p;
    while (*p && *p != '/')
      p++;
    size_t n = (size_t)(p - start);
    if (n == 1 && start[0] == '.')
      continue;
    if (n == 2 && start[0] == '.' && start[1] == '.') {
      /* Pop the last component, if any. */
      while (olen > 1 && out[olen - 1] != '/')
        olen--;
      if (olen > 1)
        olen--; /* the slash itself */
      out[olen] = 0;
      continue;
    }
    if (olen + 1 + n + 1 > sizeof out)
      return NULL;
    out[olen++] = '/';
    memcpy(out + olen, start, n);
    olen += n;
    out[olen] = 0;
  }
  if (olen == 0) {
    out[0] = '/';
    out[1] = 0;
    olen = 1;
  }
  if (abs_path == NULL) {
    abs_path = (char *)malloc(olen + 1);
    if (abs_path == NULL)
      return NULL;
  } else if (olen + 1 > maxlen) {
    return NULL;
  }
  memcpy(abs_path, out, olen + 1);
  return abs_path;
}
