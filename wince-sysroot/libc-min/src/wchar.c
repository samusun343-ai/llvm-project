/*===-- wchar.c - wide string/memory subset ----------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Straightforward implementations for the declarations in
 * include/wchar.h (Phase 1d-5: needed so libc++abi/libc++ headers
 * compile and link against libc-min).
 *
 *===----------------------------------------------------------------------===*/

#include "libc_internal.h"

#include <wchar.h>

size_t wcslen(const wchar_t *s) {
  size_t n = 0;
  while (s[n] != 0)
    ++n;
  return n;
}

wchar_t *wcscpy(wchar_t *restrict dest, const wchar_t *restrict src) {
  wchar_t *d = dest;
  while ((*d++ = *src++) != 0)
    ;
  return dest;
}

wchar_t *wcsncpy(wchar_t *restrict dest, const wchar_t *restrict src,
                 size_t n) {
  size_t i = 0;
  for (; i < n && src[i] != 0; ++i)
    dest[i] = src[i];
  for (; i < n; ++i)
    dest[i] = 0;
  return dest;
}

wchar_t *wcscat(wchar_t *restrict dest, const wchar_t *restrict src) {
  wcscpy(dest + wcslen(dest), src);
  return dest;
}

wchar_t *wcsncat(wchar_t *restrict dest, const wchar_t *restrict src,
                 size_t n) {
  wchar_t *d = dest + wcslen(dest);
  size_t i = 0;
  for (; i < n && src[i] != 0; ++i)
    d[i] = src[i];
  d[i] = 0;
  return dest;
}

int wcscmp(const wchar_t *s1, const wchar_t *s2) {
  while (*s1 != 0 && *s1 == *s2) {
    ++s1;
    ++s2;
  }
  return (int)*s1 - (int)*s2;
}

int wcsncmp(const wchar_t *s1, const wchar_t *s2, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    if (s1[i] != s2[i] || s1[i] == 0)
      return (int)s1[i] - (int)s2[i];
  }
  return 0;
}

wchar_t *wcschr(const wchar_t *s, wchar_t c) {
  for (;; ++s) {
    if (*s == c)
      return (wchar_t *)s;
    if (*s == 0)
      return NULL;
  }
}

wchar_t *wcsrchr(const wchar_t *s, wchar_t c) {
  const wchar_t *last = NULL;
  for (;; ++s) {
    if (*s == c)
      last = s;
    if (*s == 0)
      return (wchar_t *)last;
  }
}

static int wc_in(wchar_t c, const wchar_t *set) {
  for (; *set != 0; ++set)
    if (*set == c)
      return 1;
  return 0;
}

wchar_t *wcspbrk(const wchar_t *s1, const wchar_t *s2) {
  for (; *s1 != 0; ++s1)
    if (wc_in(*s1, s2))
      return (wchar_t *)s1;
  return NULL;
}

size_t wcsspn(const wchar_t *s1, const wchar_t *s2) {
  size_t n = 0;
  while (s1[n] != 0 && wc_in(s1[n], s2))
    ++n;
  return n;
}

size_t wcscspn(const wchar_t *s1, const wchar_t *s2) {
  size_t n = 0;
  while (s1[n] != 0 && !wc_in(s1[n], s2))
    ++n;
  return n;
}

wchar_t *wcsstr(const wchar_t *s1, const wchar_t *s2) {
  if (*s2 == 0)
    return (wchar_t *)s1;
  for (; *s1 != 0; ++s1) {
    size_t i = 0;
    while (s2[i] != 0 && s1[i] == s2[i])
      ++i;
    if (s2[i] == 0)
      return (wchar_t *)s1;
  }
  return NULL;
}

wchar_t *wcstok(wchar_t *restrict s1, const wchar_t *restrict s2,
                wchar_t **restrict ptr) {
  wchar_t *p = s1 != NULL ? s1 : *ptr;
  if (p == NULL)
    return NULL;
  p += wcsspn(p, s2);
  if (*p == 0) {
    *ptr = p;
    return NULL;
  }
  wchar_t *end = p + wcscspn(p, s2);
  if (*end != 0)
    *end++ = 0;
  *ptr = end;
  return p;
}

wchar_t *wmemchr(const wchar_t *s, wchar_t c, size_t n) {
  for (size_t i = 0; i < n; ++i)
    if (s[i] == c)
      return (wchar_t *)(s + i);
  return NULL;
}

int wmemcmp(const wchar_t *s1, const wchar_t *s2, size_t n) {
  for (size_t i = 0; i < n; ++i)
    if (s1[i] != s2[i])
      return (int)s1[i] - (int)s2[i];
  return 0;
}

wchar_t *wmemcpy(wchar_t *restrict dest, const wchar_t *restrict src,
                 size_t n) {
  for (size_t i = 0; i < n; ++i)
    dest[i] = src[i];
  return dest;
}

wchar_t *wmemmove(wchar_t *dest, const wchar_t *src, size_t n) {
  if (dest < src) {
    for (size_t i = 0; i < n; ++i)
      dest[i] = src[i];
  } else {
    for (size_t i = n; i > 0; --i)
      dest[i - 1] = src[i - 1];
  }
  return dest;
}

wchar_t *wmemset(wchar_t *s, wchar_t c, size_t n) {
  for (size_t i = 0; i < n; ++i)
    s[i] = c;
  return s;
}

int mbsinit(const mbstate_t *ps) { return ps == NULL || ps->__state == 0; }
