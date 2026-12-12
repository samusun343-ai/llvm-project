/*===-- wctype.c - WinCE minimal libc (Phase 3a) ------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * C-locale wide classification plus unambiguous non-ASCII ranges;
 * see wctype.h for the documented limits.
 *
 *===----------------------------------------------------------------------===*/
#include <stddef.h>
#include <string.h>
#include <wctype.h>

int iswdigit(wint_t c) { return c >= '0' && c <= '9'; }
int iswxdigit(wint_t c) {
  return iswdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
int iswupper(wint_t c) {
  return (c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7);
}
int iswlower(wint_t c) {
  return (c >= 'a' && c <= 'z') || (c >= 0xDF && c <= 0xFF && c != 0xF7);
}
int iswalpha(wint_t c) {
  if (c < 0x80)
    return iswupper(c) || iswlower(c);
  /* Non-ASCII: letters in the Latin/Greek/Cyrillic/CJK/kana/hangul
   * blocks.  This is a range approximation, not a Unicode table. */
  return (c >= 0xAA && c <= 0x2FF) || (c >= 0x370 && c <= 0x52F) ||
         (c >= 0x3040 && c <= 0x30FF) || (c >= 0x3400 && c <= 0x9FFF) ||
         (c >= 0xAC00 && c <= 0xD7AF) || (c >= 0xF900 && c <= 0xFAFF);
}
int iswalnum(wint_t c) { return iswalpha(c) || iswdigit(c); }
int iswspace(wint_t c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' ||
         c == '\r' || c == 0x85 || c == 0xA0 || c == 0x3000;
}
int iswblank(wint_t c) { return c == ' ' || c == '\t'; }
int iswcntrl(wint_t c) { return c < 0x20 || (c >= 0x7F && c < 0xA0); }
int iswpunct(wint_t c) {
  if (c < 0x80)
    return c > 0x20 && c < 0x7F && !iswalnum(c);
  return (c >= 0x2000 && c <= 0x206F) || (c >= 0x3001 && c <= 0x303F) ||
         (c >= 0xFF01 && c <= 0xFF0F) || (c >= 0xFF1A && c <= 0xFF20);
}
int iswprint(wint_t c) { return !iswcntrl(c) && c != 0x2028 && c != 0x2029; }
int iswgraph(wint_t c) { return iswprint(c) && !iswspace(c); }

wint_t towlower(wint_t c) {
  if (c >= 'A' && c <= 'Z')
    return c + ('a' - 'A');
  if (c >= 0xC0 && c <= 0xDE && c != 0xD7)
    return c + 0x20;
  return c;
}
wint_t towupper(wint_t c) {
  if (c >= 'a' && c <= 'z')
    return c - ('a' - 'A');
  if (c >= 0xE0 && c <= 0xFE && c != 0xF7)
    return c - 0x20;
  if (c == 0xFF)
    return 0x178;
  return c;
}

/* wctype/wctrans descriptors: small integers indexing the tables. */
enum {
  WC_ALNUM = 1, WC_ALPHA, WC_BLANK, WC_CNTRL, WC_DIGIT, WC_GRAPH,
  WC_LOWER, WC_PRINT, WC_PUNCT, WC_SPACE, WC_UPPER, WC_XDIGIT
};
static const struct {
  const char *name;
  wctype_t id;
} wctype_names[] = {
    {"alnum", WC_ALNUM}, {"alpha", WC_ALPHA}, {"blank", WC_BLANK},
    {"cntrl", WC_CNTRL}, {"digit", WC_DIGIT}, {"graph", WC_GRAPH},
    {"lower", WC_LOWER}, {"print", WC_PRINT}, {"punct", WC_PUNCT},
    {"space", WC_SPACE}, {"upper", WC_UPPER}, {"xdigit", WC_XDIGIT},
};

wctype_t wctype(const char *property) {
  if (!property)
    return 0;
  for (size_t i = 0; i < sizeof wctype_names / sizeof wctype_names[0]; i++)
    if (strcmp(property, wctype_names[i].name) == 0)
      return wctype_names[i].id;
  return 0;
}

int iswctype(wint_t c, wctype_t desc) {
  switch (desc) {
  case WC_ALNUM: return iswalnum(c);
  case WC_ALPHA: return iswalpha(c);
  case WC_BLANK: return iswblank(c);
  case WC_CNTRL: return iswcntrl(c);
  case WC_DIGIT: return iswdigit(c);
  case WC_GRAPH: return iswgraph(c);
  case WC_LOWER: return iswlower(c);
  case WC_PRINT: return iswprint(c);
  case WC_PUNCT: return iswpunct(c);
  case WC_SPACE: return iswspace(c);
  case WC_UPPER: return iswupper(c);
  case WC_XDIGIT: return iswxdigit(c);
  default: return 0;
  }
}

enum { WT_TOLOWER = 1, WT_TOUPPER = 2 };
wctrans_t wctrans(const char *property) {
  if (!property)
    return 0;
  if (strcmp(property, "tolower") == 0)
    return WT_TOLOWER;
  if (strcmp(property, "toupper") == 0)
    return WT_TOUPPER;
  return 0;
}
wint_t towctrans(wint_t c, wctrans_t desc) {
  if (desc == WT_TOLOWER)
    return towlower(c);
  if (desc == WT_TOUPPER)
    return towupper(c);
  return c;
}

/* *_l variants: classification is the same in every built-in
 * locale (see locale.h). */
#define WCTYPE_L(name)                                                         \
  int name##_l(wint_t c, locale_t locale) {                                    \
    (void)locale;                                                              \
    return name(c);                                                            \
  }
WCTYPE_L(iswalnum) WCTYPE_L(iswalpha) WCTYPE_L(iswblank) WCTYPE_L(iswcntrl)
WCTYPE_L(iswdigit) WCTYPE_L(iswgraph) WCTYPE_L(iswlower) WCTYPE_L(iswprint)
WCTYPE_L(iswpunct) WCTYPE_L(iswspace) WCTYPE_L(iswupper) WCTYPE_L(iswxdigit)
#undef WCTYPE_L
int iswctype_l(wint_t c, wctype_t desc, locale_t locale) {
  (void)locale;
  return iswctype(c, desc);
}
wctype_t wctype_l(const char *property, locale_t locale) {
  (void)locale;
  return wctype(property);
}
wint_t towlower_l(wint_t c, locale_t locale) {
  (void)locale;
  return towlower(c);
}
wint_t towupper_l(wint_t c, locale_t locale) {
  (void)locale;
  return towupper(c);
}
wint_t towctrans_l(wint_t c, wctrans_t desc, locale_t locale) {
  (void)locale;
  return towctrans(c, desc);
}
wctrans_t wctrans_l(const char *property, locale_t locale) {
  (void)locale;
  return wctrans(property);
}
