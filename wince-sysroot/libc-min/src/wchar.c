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

/* --- Phase 3a: UTF-8 <-> UTF-16 multibyte conversion --- */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* Decode one UTF-8 code point from s[0..n).  Returns bytes consumed,
 * 0 if incomplete, -1 if invalid. */
static int utf8_decode(const unsigned char *s, size_t n, uint32_t *cp) {
  if (n == 0)
    return 0;
  unsigned char c = s[0];
  if (c < 0x80) {
    *cp = c;
    return 1;
  }
  int len;
  uint32_t min_cp;
  if ((c & 0xE0) == 0xC0) {
    len = 2;
    *cp = c & 0x1F;
    min_cp = 0x80;
  } else if ((c & 0xF0) == 0xE0) {
    len = 3;
    *cp = c & 0x0F;
    min_cp = 0x800;
  } else if ((c & 0xF8) == 0xF0) {
    len = 4;
    *cp = c & 0x07;
    min_cp = 0x10000;
  } else {
    return -1;
  }
  if (n < (size_t)len)
    return 0;
  for (int i = 1; i < len; i++) {
    if ((s[i] & 0xC0) != 0x80)
      return -1;
    *cp = (*cp << 6) | (s[i] & 0x3F);
  }
  if (*cp < min_cp || *cp > 0x10FFFF || (*cp >= 0xD800 && *cp <= 0xDFFF))
    return -1; /* overlong, out of range, or surrogate */
  return len;
}

/* Encode one code point as UTF-8; returns bytes written (<=4). */
static size_t utf8_encode(char *dst, uint32_t cp) {
  if (cp < 0x80) {
    dst[0] = (char)cp;
    return 1;
  }
  if (cp < 0x800) {
    dst[0] = (char)(0xC0 | (cp >> 6));
    dst[1] = (char)(0x80 | (cp & 0x3F));
    return 2;
  }
  if (cp < 0x10000) {
    dst[0] = (char)(0xE0 | (cp >> 12));
    dst[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    dst[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
  }
  dst[0] = (char)(0xF0 | (cp >> 18));
  dst[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
  dst[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
  dst[3] = (char)(0x80 | (cp & 0x3F));
  return 4;
}

size_t mbrtowc(wchar_t *restrict pwc, const char *restrict s, size_t n,
               mbstate_t *restrict ps) {
  static mbstate_t internal;
  if (!ps)
    ps = &internal;
  if (!s) {
    ps->__state = 0;
    ps->__wc = 0;
    return 0;
  }
  /* A pending low surrogate from a supplementary character is
   * delivered first, consuming no input. */
  if (ps->__state == 1) {
    if (pwc)
      *pwc = ps->__wc;
    ps->__state = 0;
    return 0;
  }
  uint32_t cp;
  int used = utf8_decode((const unsigned char *)s, n, &cp);
  if (used == 0)
    return (size_t)-2; /* incomplete */
  if (used < 0) {
    errno = EILSEQ;
    return (size_t)-1;
  }
  if (cp == 0) {
    if (pwc)
      *pwc = 0;
    return 0;
  }
  if (cp > 0xFFFF) {
    cp -= 0x10000;
    if (pwc)
      *pwc = (wchar_t)(0xD800 + (cp >> 10));
    ps->__wc = (wchar_t)(0xDC00 + (cp & 0x3FF));
    ps->__state = 1;
  } else if (pwc) {
    *pwc = (wchar_t)cp;
  }
  return (size_t)used;
}

size_t wcrtomb(char *restrict s, wchar_t wc, mbstate_t *restrict ps) {
  static mbstate_t internal;
  if (!ps)
    ps = &internal;
  if (!s) {
    ps->__state = 0;
    ps->__wc = 0;
    return 1; /* no shift sequences */
  }
  uint32_t cp = wc;
  if (ps->__state == 2) {
    /* Expecting the low surrogate. */
    if (wc < 0xDC00 || wc > 0xDFFF) {
      ps->__state = 0;
      errno = EILSEQ;
      return (size_t)-1;
    }
    cp = 0x10000 + (((uint32_t)ps->__wc - 0xD800) << 10) + (wc - 0xDC00);
    ps->__state = 0;
  } else if (wc >= 0xD800 && wc <= 0xDBFF) {
    ps->__wc = wc;
    ps->__state = 2;
    return 0; /* nothing emitted yet */
  } else if (wc >= 0xDC00 && wc <= 0xDFFF) {
    errno = EILSEQ;
    return (size_t)-1;
  }
  return utf8_encode(s, cp);
}

size_t mbrlen(const char *restrict s, size_t n, mbstate_t *restrict ps) {
  return mbrtowc(NULL, s, n, ps);
}

size_t mbsnrtowcs(wchar_t *restrict dst, const char **restrict src,
                  size_t nms, size_t len, mbstate_t *restrict ps) {
  static mbstate_t internal;
  if (!ps)
    ps = &internal;
  const char *p = *src;
  size_t written = 0;
  while (nms > 0) {
    wchar_t wc;
    size_t used = mbrtowc(&wc, p, nms, ps);
    if (used == (size_t)-1)
      return (size_t)-1;
    if (used == (size_t)-2)
      break;
    if (dst) {
      if (written >= len)
        break;
      dst[written] = wc;
    }
    written++;
    if (wc == 0) {
      *src = NULL;
      return written - 1;
    }
    p += used;
    nms -= used;
    /* Pending low surrogate: deliver without consuming input. */
    while (ps->__state == 1) {
      used = mbrtowc(&wc, p, nms, ps);
      if (dst) {
        if (written >= len) {
          *src = p;
          return written;
        }
        dst[written] = wc;
      }
      written++;
    }
  }
  *src = p;
  return written;
}

size_t mbsrtowcs(wchar_t *restrict dst, const char **restrict src, size_t len,
                 mbstate_t *restrict ps) {
  return mbsnrtowcs(dst, src, (size_t)-1, len, ps);
}

size_t wcsnrtombs(char *restrict dst, const wchar_t **restrict src,
                  size_t nwc, size_t len, mbstate_t *restrict ps) {
  static mbstate_t internal;
  if (!ps)
    ps = &internal;
  const wchar_t *p = *src;
  size_t written = 0;
  while (nwc > 0) {
    char tmp[4];
    size_t used = wcrtomb(tmp, *p, ps);
    if (used == (size_t)-1)
      return (size_t)-1;
    if (dst && written + used > len)
      break;
    if (dst)
      memcpy(dst + written, tmp, used);
    written += used;
    if (*p == 0) {
      *src = NULL;
      return written - 1;
    }
    p++;
    nwc--;
  }
  *src = p;
  return written;
}

size_t wcsrtombs(char *restrict dst, const wchar_t **restrict src, size_t len,
                 mbstate_t *restrict ps) {
  return wcsnrtombs(dst, src, (size_t)-1, len, ps);
}

size_t mbstowcs(wchar_t *restrict dst, const char *restrict src, size_t len) {
  mbstate_t ps = {0, 0};
  const char *p = src;
  return mbsrtowcs(dst, &p, len, &ps);
}
size_t wcstombs(char *restrict dst, const wchar_t *restrict src, size_t len) {
  mbstate_t ps = {0, 0};
  const wchar_t *p = src;
  return wcsrtombs(dst, &p, len, &ps);
}

int mblen(const char *s, size_t n) {
  if (!s)
    return 0;
  size_t r = mbrlen(s, n, NULL);
  return r == (size_t)-1 || r == (size_t)-2 ? -1 : (int)r;
}
int mbtowc(wchar_t *restrict pwc, const char *restrict s, size_t n) {
  if (!s)
    return 0;
  size_t r = mbrtowc(pwc, s, n, NULL);
  return r == (size_t)-1 || r == (size_t)-2 ? -1 : (int)r;
}
int wctomb(char *s, wchar_t wc) {
  if (!s)
    return 0;
  size_t r = wcrtomb(s, wc, NULL);
  return r == (size_t)-1 ? -1 : (int)r;
}
wint_t btowc(int c) { return c < 0 || c > 0x7F ? (wint_t)-1 : (wint_t)c; }
int wctob(wint_t c) { return c > 0x7F ? -1 : (int)c; }

int wcscoll(const wchar_t *s1, const wchar_t *s2) { return wcscmp(s1, s2); }
size_t wcsxfrm(wchar_t *restrict dest, const wchar_t *restrict src,
               size_t n) {
  size_t len = wcslen(src);
  if (n > 0) {
    size_t copy = len < n - 1 ? len : n - 1;
    wmemcpy(dest, src, copy);
    dest[copy] = 0;
  }
  return len;
}
wchar_t *wcsdup(const wchar_t *s) {
  size_t len = wcslen(s) + 1;
  wchar_t *copy = malloc(len * sizeof(wchar_t));
  if (copy)
    wmemcpy(copy, s, len);
  return copy;
}

/* wcsto* via UTF-8 conversion + the narrow parsers, mapping the end
 * pointer back by counting converted units. */
static char *wcs_to_utf8(const wchar_t *str, size_t *units_out) {
  size_t bytes = wcstombs(NULL, str, 0);
  if (bytes == (size_t)-1)
    return NULL;
  char *buf = malloc(bytes + 1);
  if (!buf)
    return NULL;
  wcstombs(buf, str, bytes + 1);
  *units_out = wcslen(str);
  return buf;
}
static const wchar_t *map_endptr(const wchar_t *str, const char *utf8,
                                 const char *end) {
  /* Count code points consumed in the UTF-8 form; each is 1 or 2
   * UTF-16 units. */
  size_t units = 0;
  const char *p = utf8;
  while (p < end) {
    uint32_t cp;
    int used = utf8_decode((const unsigned char *)p, (size_t)(end - p), &cp);
    if (used <= 0)
      break;
    units += cp > 0xFFFF ? 2 : 1;
    p += used;
  }
  return str + units;
}

#define WCSTO_IMPL(name, type, narrow)                                         \
  type name(const wchar_t *restrict str, wchar_t **restrict endptr,           \
            int base) {                                                        \
    size_t units;                                                              \
    char *utf8 = wcs_to_utf8(str, &units);                                     \
    if (!utf8) {                                                               \
      if (endptr)                                                              \
        *endptr = (wchar_t *)str;                                              \
      return 0;                                                                \
    }                                                                          \
    char *end = NULL;                                                          \
    type value = narrow(utf8, &end, base);                                     \
    if (endptr)                                                                \
      *endptr = (wchar_t *)map_endptr(str, utf8, end);                         \
    free(utf8);                                                                \
    return value;                                                              \
  }
WCSTO_IMPL(wcstol, long, strtol)
WCSTO_IMPL(wcstoul, unsigned long, strtoul)
WCSTO_IMPL(wcstoll, long long, strtoll)
WCSTO_IMPL(wcstoull, unsigned long long, strtoull)
#undef WCSTO_IMPL

double wcstod(const wchar_t *restrict str, wchar_t **restrict endptr) {
  size_t units;
  char *utf8 = wcs_to_utf8(str, &units);
  if (!utf8) {
    if (endptr)
      *endptr = (wchar_t *)str;
    return 0;
  }
  char *end = NULL;
  double value = strtod(utf8, &end);
  if (endptr)
    *endptr = (wchar_t *)map_endptr(str, utf8, end);
  free(utf8);
  return value;
}
float wcstof(const wchar_t *restrict str, wchar_t **restrict endptr) {
  return (float)wcstod(str, endptr);
}
long double wcstold(const wchar_t *restrict str, wchar_t **restrict endptr) {
  return wcstod(str, endptr);
}

#include <time.h>
size_t wcsftime(wchar_t *restrict s, size_t maxsize,
                const wchar_t *restrict format,
                const struct tm *restrict tm) {
  size_t flen = wcslen(format);
  char *fmt = malloc(flen * 4 + 1);
  if (!fmt)
    return 0;
  if (wcstombs(fmt, format, flen * 4 + 1) == (size_t)-1) {
    free(fmt);
    return 0;
  }
  size_t cap = maxsize * 4 + 64;
  char *out = malloc(cap);
  if (!out) {
    free(fmt);
    return 0;
  }
  size_t len = strftime(out, cap, fmt, tm);
  free(fmt);
  if (len == 0) {
    free(out);
    return 0;
  }
  size_t units = mbstowcs(s, out, maxsize > 0 ? maxsize - 1 : 0);
  free(out);
  if (units == (size_t)-1)
    return 0;
  if (maxsize > 0)
    s[units] = 0;
  return units;
}

/* --- MSVC CRT names (design/msvc.md).  ASCII case folding only,
 * like _stricmp; non-ASCII units compare as themselves. --- */

static wchar_t ascii_wlower(wchar_t c) {
  return (c >= L'A' && c <= L'Z') ? (wchar_t)(c + (L'a' - L'A')) : c;
}

int _wcsicmp(const wchar_t *s1, const wchar_t *s2) {
  for (;;) {
    wchar_t ca = ascii_wlower(*s1);
    wchar_t cb = ascii_wlower(*s2);
    if (ca != cb)
      return ca < cb ? -1 : 1;
    if (*s1 == 0)
      return 0;
    s1++;
    s2++;
  }
}

int _wcsnicmp(const wchar_t *s1, const wchar_t *s2, size_t n) {
  for (size_t i = 0; i < n; i++) {
    wchar_t ca = ascii_wlower(s1[i]);
    wchar_t cb = ascii_wlower(s2[i]);
    if (ca != cb)
      return ca < cb ? -1 : 1;
    if (s1[i] == 0)
      return 0;
  }
  return 0;
}

wchar_t *_wcsdup(const wchar_t *s) { return wcsdup(s); }

wchar_t *_wcslwr(wchar_t *s) {
  for (wchar_t *p = s; *p; p++)
    *p = ascii_wlower(*p);
  return s;
}

wchar_t *_wcsupr(wchar_t *s) {
  for (wchar_t *p = s; *p; p++)
    if (*p >= L'a' && *p <= L'z')
      *p = (wchar_t)(*p - (L'a' - L'A'));
  return s;
}
