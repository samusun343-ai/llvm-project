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
