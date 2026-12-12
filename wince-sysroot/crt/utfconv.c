//===-- utfconv.c - UTF-16 <-> UTF-8 boundary conversion ---------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "utfconv.h"

#define REPLACEMENT 0xFFFDu

/* Decode one code point from UTF-16. *units is the remaining length
 * (SIZE_MAX-ish sentinel not used; callers pass a real bound or scan for
 * NUL first). Returns units consumed (1 or 2). */
static size_t decode16(const uint16_t *src, size_t units, uint32_t *cp) {
  uint32_t u = src[0];
  if (u >= 0xD800u && u <= 0xDBFFu) {
    if (units >= 2 && src[1] >= 0xDC00u && src[1] <= 0xDFFFu) {
      *cp = 0x10000u + ((u - 0xD800u) << 10) + (src[1] - 0xDC00u);
      return 2;
    }
    *cp = REPLACEMENT; /* lone high surrogate */
    return 1;
  }
  if (u >= 0xDC00u && u <= 0xDFFFu) {
    *cp = REPLACEMENT; /* lone low surrogate */
    return 1;
  }
  *cp = u;
  return 1;
}

static size_t utf8_len_of(uint32_t cp) {
  if (cp < 0x80u)
    return 1;
  if (cp < 0x800u)
    return 2;
  if (cp < 0x10000u)
    return 3;
  return 4;
}

static size_t encode8(char *dst, uint32_t cp) {
  unsigned char *d = (unsigned char *)dst;
  if (cp < 0x80u) {
    d[0] = (unsigned char)cp;
    return 1;
  }
  if (cp < 0x800u) {
    d[0] = (unsigned char)(0xC0u | (cp >> 6));
    d[1] = (unsigned char)(0x80u | (cp & 0x3Fu));
    return 2;
  }
  if (cp < 0x10000u) {
    d[0] = (unsigned char)(0xE0u | (cp >> 12));
    d[1] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
    d[2] = (unsigned char)(0x80u | (cp & 0x3Fu));
    return 3;
  }
  d[0] = (unsigned char)(0xF0u | (cp >> 18));
  d[1] = (unsigned char)(0x80u | ((cp >> 12) & 0x3Fu));
  d[2] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
  d[3] = (unsigned char)(0x80u | (cp & 0x3Fu));
  return 4;
}

static size_t strlen16(const uint16_t *src) {
  size_t n = 0;
  while (src[n] != 0)
    ++n;
  return n;
}

size_t __wince_utf16n_to_utf8(char *dst, size_t dst_cap, const uint16_t *src,
                              size_t src_units) {
  size_t in = 0, out = 0;
  while (in < src_units) {
    uint32_t cp;
    size_t used = decode16(src + in, src_units - in, &cp);
    size_t need = utf8_len_of(cp);
    if (dst != NULL) {
      if (out + need >= dst_cap) /* keep room for NUL; stop at boundary */
        break;
      encode8(dst + out, cp);
    }
    out += need;
    in += used;
  }
  if (dst != NULL && dst_cap > 0)
    dst[out < dst_cap ? out : dst_cap - 1] = '\0';
  return out;
}

size_t __wince_utf16_to_utf8_len(const uint16_t *src) {
  return __wince_utf16n_to_utf8(NULL, 0, src, strlen16(src));
}

size_t __wince_utf16_to_utf8(char *dst, size_t dst_cap, const uint16_t *src) {
  return __wince_utf16n_to_utf8(dst, dst_cap, src, strlen16(src));
}

/* Decode one code point from UTF-8. Overlong forms, surrogates and
 * values above U+10FFFF are invalid and yield U+FFFD consuming 1 byte,
 * so resynchronisation is simple and total. */
static size_t decode8(const unsigned char *src, uint32_t *cp) {
  unsigned char c = src[0];
  if (c < 0x80u) {
    *cp = c;
    return 1;
  }
  if (c >= 0xC2u && c <= 0xDFu && (src[1] & 0xC0u) == 0x80u) {
    *cp = ((uint32_t)(c & 0x1Fu) << 6) | (src[1] & 0x3Fu);
    return 2;
  }
  if (c >= 0xE0u && c <= 0xEFu && (src[1] & 0xC0u) == 0x80u &&
      (src[2] & 0xC0u) == 0x80u) {
    uint32_t v = ((uint32_t)(c & 0x0Fu) << 12) |
                 ((uint32_t)(src[1] & 0x3Fu) << 6) | (src[2] & 0x3Fu);
    if (v >= 0x800u && !(v >= 0xD800u && v <= 0xDFFFu)) {
      *cp = v;
      return 3;
    }
  }
  if (c >= 0xF0u && c <= 0xF4u && (src[1] & 0xC0u) == 0x80u &&
      (src[2] & 0xC0u) == 0x80u && (src[3] & 0xC0u) == 0x80u) {
    uint32_t v = ((uint32_t)(c & 0x07u) << 18) |
                 ((uint32_t)(src[1] & 0x3Fu) << 12) |
                 ((uint32_t)(src[2] & 0x3Fu) << 6) | (src[3] & 0x3Fu);
    if (v >= 0x10000u && v <= 0x10FFFFu) {
      *cp = v;
      return 4;
    }
  }
  *cp = REPLACEMENT;
  return 1;
}

static size_t utf16_len_of(uint32_t cp) { return cp < 0x10000u ? 1 : 2; }

size_t __wince_utf8_to_utf16_len(const char *src) {
  const unsigned char *s = (const unsigned char *)src;
  size_t out = 0;
  while (*s != 0) {
    uint32_t cp;
    s += decode8(s, &cp);
    out += utf16_len_of(cp);
  }
  return out;
}

size_t __wince_utf8_to_utf16(uint16_t *dst, size_t dst_cap, const char *src) {
  const unsigned char *s = (const unsigned char *)src;
  size_t out = 0;
  while (*s != 0) {
    uint32_t cp;
    size_t used = decode8(s, &cp);
    size_t need = utf16_len_of(cp);
    if (dst != NULL) {
      if (out + need >= dst_cap)
        break;
      if (need == 1) {
        dst[out] = (uint16_t)cp;
      } else {
        uint32_t v = cp - 0x10000u;
        dst[out] = (uint16_t)(0xD800u + (v >> 10));
        dst[out + 1] = (uint16_t)(0xDC00u + (v & 0x3FFu));
      }
    }
    out += need;
    s += used;
  }
  if (dst != NULL && dst_cap > 0)
    dst[out < dst_cap ? out : dst_cap - 1] = 0;
  return out;
}
