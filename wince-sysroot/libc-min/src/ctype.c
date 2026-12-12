/*===-- ctype.c - C-locale character classification ----------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*/

#include <ctype.h>

int isalpha(int c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}
int isdigit(int c) { return c >= '0' && c <= '9'; }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isspace(int c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' ||
         c == '\r';
}
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isxdigit(int c) {
  return isdigit(c) || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
}
int isprint(int c) { return c >= 0x20 && c < 0x7f; }
int isgraph(int c) { return c > 0x20 && c < 0x7f; }
int ispunct(int c) { return isgraph(c) && !isalnum(c); }
int iscntrl(int c) { return (c >= 0 && c < 0x20) || c == 0x7f; }
int isblank(int c) { return c == ' ' || c == '\t'; }
int toupper(int c) { return islower(c) ? c - 'a' + 'A' : c; }
int tolower(int c) { return isupper(c) ? c - 'A' + 'a' : c; }

/* *_l variants: classification is the same in every built-in
 * locale (see locale.h). */
#define CTYPE_L(name)                                                          \
  int name##_l(int c, locale_t locale) {                                       \
    (void)locale;                                                              \
    return name(c);                                                            \
  }
CTYPE_L(isalpha) CTYPE_L(isdigit) CTYPE_L(isalnum) CTYPE_L(isspace)
CTYPE_L(isupper) CTYPE_L(islower) CTYPE_L(isxdigit) CTYPE_L(isprint)
CTYPE_L(ispunct) CTYPE_L(iscntrl) CTYPE_L(isgraph) CTYPE_L(isblank)
CTYPE_L(toupper) CTYPE_L(tolower)
#undef CTYPE_L
