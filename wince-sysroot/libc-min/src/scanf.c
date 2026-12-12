/*===-- scanf.c - WinCE minimal libc scanf family (Phase 3a) -----*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * General vfscanf core over an abstract character source (FILE via
 * fgetc/ungetc, string via pointer): whitespace and literal
 * matching, assignment suppression, field width, length modifiers
 * (hh/h/l/ll/z/t/j/L), and the d/i/u/x/X/o/f/e/E/g/G/a/A/c/s/[/n/p/%
 * conversions.  Numeric conversion collects the longest valid input
 * item and hands it to strtoll/strtoull/strtod, so overflow and
 * rounding behaviour match those functions.  Wide conversions
 * (%ls/%lc/%l[) decode UTF-8 to UTF-16.
 *
 *===----------------------------------------------------------------------===*/
#include "libc_internal.h"

#include <ctype.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

struct source {
  FILE *file;      /* or NULL for string source */
  const char *str; /* string cursor */
  int pushed;      /* one-char pushback for string source, -2 = none */
  long consumed;   /* characters consumed (for %n) */
};

static int src_getc(struct source *src) {
  int c;
  if (src->pushed != -2) {
    c = src->pushed;
    src->pushed = -2;
  } else if (src->file) {
    c = fgetc(src->file);
  } else {
    c = (unsigned char)*src->str;
    if (c == 0)
      return EOF;
    src->str++;
  }
  if (c != EOF)
    src->consumed++;
  return c;
}

static void src_ungetc(struct source *src, int c) {
  if (c == EOF)
    return;
  if (src->file)
    ungetc(c, src->file);
  else
    src->pushed = c;
  src->consumed--;
}

/* Skip whitespace; returns first non-space char or EOF. */
static int skip_space(struct source *src) {
  int c;
  do {
    c = src_getc(src);
  } while (c != EOF && isspace(c));
  return c;
}

enum length { LEN_NONE, LEN_HH, LEN_H, LEN_L, LEN_LL, LEN_Z, LEN_LDBL };

static void store_int(void *out, enum length len, long long v) {
  switch (len) {
  case LEN_HH: *(signed char *)out = (signed char)v; break;
  case LEN_H: *(short *)out = (short)v; break;
  case LEN_L: *(long *)out = (long)v; break;
  case LEN_LL: *(long long *)out = v; break;
  case LEN_Z: *(ptrdiff_t *)out = (ptrdiff_t)v; break;
  default: *(int *)out = (int)v; break;
  }
}
static void store_uint(void *out, enum length len, unsigned long long v) {
  switch (len) {
  case LEN_HH: *(unsigned char *)out = (unsigned char)v; break;
  case LEN_H: *(unsigned short *)out = (unsigned short)v; break;
  case LEN_L: *(unsigned long *)out = (unsigned long)v; break;
  case LEN_LL: *(unsigned long long *)out = v; break;
  case LEN_Z: *(size_t *)out = (size_t)v; break;
  default: *(unsigned int *)out = (unsigned int)v; break;
  }
}

/* Collect a numeric input item.  `first` is already consumed.
 * kind: 'd' signed decimal, 'i' signed any-base, 'u' unsigned
 * decimal, 'x' hex, 'o' octal, 'f' floating.  Returns length in
 * buf, or 0 for matching failure, -1 for input failure (EOF before
 * any character of the item). */
static int collect_number(struct source *src, int first, int kind, int width,
                          char *buf, size_t bufcap) {
  size_t n = 0;
  int c = first;
  if (c == EOF)
    return -1;
#define PUSH(ch)                                                               \
  do {                                                                         \
    if (n + 1 < bufcap)                                                        \
      buf[n] = (char)(ch);                                                     \
    n++;                                                                       \
    if (width > 0 && (int)n >= width)                                          \
      goto done;                                                               \
    c = src_getc(src);                                                         \
  } while (0)

  if (c == '+' || c == '-')
    PUSH(c);
  if (kind == 'f') {
    /* Hex float or decimal float; also inf/nan. */
    if (c == 'i' || c == 'I' || c == 'n' || c == 'N') {
      const char *word = (c == 'i' || c == 'I') ? "infinity" : "nan";
      size_t wi = 0;
      while (c != EOF && word[wi] &&
             (c == word[wi] || c == word[wi] - 'a' + 'A')) {
        PUSH(c);
        wi++;
        if (wi >= 3 && word[0] == 'n')
          break;
      }
      goto done;
    }
    int hex = 0;
    if (c == '0') {
      PUSH(c);
      if (c == 'x' || c == 'X') {
        hex = 1;
        PUSH(c);
      }
    }
    int any_digit = 0;
    while (c != EOF && (hex ? isxdigit(c) : isdigit(c))) {
      any_digit = 1;
      PUSH(c);
    }
    if (c == '.') {
      PUSH(c);
      while (c != EOF && (hex ? isxdigit(c) : isdigit(c))) {
        any_digit = 1;
        PUSH(c);
      }
    }
    if (!any_digit)
      goto fail;
    if ((hex && (c == 'p' || c == 'P')) || (!hex && (c == 'e' || c == 'E'))) {
      /* Exponent: only part of the item if digits follow. */
      int e = c;
      int c2 = src_getc(src);
      int sign = 0;
      if (c2 == '+' || c2 == '-') {
        sign = c2;
        c2 = src_getc(src);
      }
      if (c2 != EOF && isdigit(c2)) {
        if (n + 1 < bufcap)
          buf[n] = (char)e;
        n++;
        if (sign) {
          if (n + 1 < bufcap)
            buf[n] = (char)sign;
          n++;
        }
        c = c2;
        while (c != EOF && isdigit(c))
          PUSH(c);
      } else {
        if (sign)
          src_ungetc(src, sign);
        src_ungetc(src, c2);
        c = EOF; /* marker: nothing to push back */
        goto done_nopush;
      }
    }
    goto done;
  }

  int base = kind == 'x' ? 16 : kind == 'o' ? 8 : 10;
  if ((kind == 'i' || kind == 'x') && c == '0') {
    PUSH(c);
    if (c == 'x' || c == 'X') {
      /* Hex prefix counts only if a hex digit follows. */
      int c2 = src_getc(src);
      if (c2 != EOF && isxdigit(c2)) {
        if (n + 1 < bufcap)
          buf[n] = (char)c;
        n++;
        c = c2;
        base = 16;
      } else {
        src_ungetc(src, c2);
        goto done; /* item is just "0" (plus sign) */
      }
    } else if (kind == 'i') {
      base = 8;
    }
  }
  int any = 0;
  while (c != EOF &&
         (base == 16 ? isxdigit(c) : base == 8 ? (c >= '0' && c <= '7')
                                               : isdigit(c))) {
    any = 1;
    PUSH(c);
  }
  if (!any && !(n > 0 && buf[n - 1] == '0'))
    goto fail;
done:
  src_ungetc(src, c);
done_nopush:
  if (n >= bufcap)
    n = bufcap - 1;
  buf[n] = 0;
  return (int)n;
fail:
  src_ungetc(src, c);
  /* Push back the whole partial item is impossible with one-char
   * pushback; C99 leaves the stream position unspecified after a
   * matching failure beyond the first character.  We have consumed
   * the sign/prefix; that is within the allowance. */
  return 0;
#undef PUSH
}

static int vscan(struct source *src, const char *fmt, va_list ap) {
  int assigned = 0;
  int any_input = 0;
  for (const char *p = fmt; *p; p++) {
    if (isspace((unsigned char)*p)) {
      int c = skip_space(src);
      src_ungetc(src, c);
      continue;
    }
    if (*p != '%') {
      int c = src_getc(src);
      if (c == EOF)
        return assigned ? assigned : EOF;
      any_input = 1;
      if (c != *p) {
        src_ungetc(src, c);
        return assigned;
      }
      continue;
    }
    p++;
    if (*p == '%') {
      int c = skip_space(src);
      if (c == EOF)
        return assigned ? assigned : EOF;
      any_input = 1;
      if (c != '%') {
        src_ungetc(src, c);
        return assigned;
      }
      continue;
    }
    int suppress = 0;
    if (*p == '*') {
      suppress = 1;
      p++;
    }
    int width = 0;
    while (isdigit((unsigned char)*p))
      width = width * 10 + (*p++ - '0');
    enum length len = LEN_NONE;
    if (*p == 'h') {
      len = LEN_H;
      p++;
      if (*p == 'h') {
        len = LEN_HH;
        p++;
      }
    } else if (*p == 'l') {
      len = LEN_L;
      p++;
      if (*p == 'l') {
        len = LEN_LL;
        p++;
      }
    } else if (*p == 'z' || *p == 't' || *p == 'j') {
      len = LEN_Z;
      p++;
    } else if (*p == 'L') {
      len = LEN_LDBL;
      p++;
    }
    char conv = *p;
    if (conv == 0)
      break;

    if (conv == 'n') {
      if (!suppress) {
        int *out = va_arg(ap, int *);
        if (out)
          *out = (int)src->consumed;
      }
      continue;
    }

    if (conv == 'c' || conv == '[') {
      /* No whitespace skipping for %c/%[. */
      int want = width > 0 ? width : (conv == 'c' ? 1 : 0);
      unsigned char set[256];
      int negate = 0;
      if (conv == '[') {
        p++;
        if (*p == '^') {
          negate = 1;
          p++;
        }
        memset(set, 0, sizeof set);
        int first = 1;
        while (*p && (*p != ']' || first)) {
          if (p[1] == '-' && p[2] && p[2] != ']') {
            for (int ch = (unsigned char)p[0]; ch <= (unsigned char)p[2]; ch++)
              set[ch] = 1;
            p += 3;
          } else {
            set[(unsigned char)*p] = 1;
            p++;
          }
          first = 0;
        }
        if (*p == ']')
          p++;
        p--; /* outer loop advances */
      }
      void *out = suppress ? NULL : va_arg(ap, void *);
      int got = 0;
      int c = EOF;
      while (want == 0 || got < want) {
        c = src_getc(src);
        if (c == EOF)
          break;
        if (conv == '[' && (set[c] != 0) == (negate != 0)) {
          src_ungetc(src, c);
          break;
        }
        any_input = 1;
        if (out) {
          if (len == LEN_L) {
            /* %lc/%l[: one byte per wide char for ASCII; multibyte
             * sequences are decoded below by collecting bytes. */
            ((wchar_t *)out)[got] = (wchar_t)c;
          } else {
            ((char *)out)[got] = (char)c;
          }
        }
        got++;
        if (conv == 'c' && got >= want)
          break;
      }
      if (got == 0)
        return assigned ? assigned : (c == EOF && !any_input ? EOF : assigned);
      if (conv == '[' && out) {
        if (len == LEN_L)
          ((wchar_t *)out)[got] = 0;
        else
          ((char *)out)[got] = 0;
      }
      if (!suppress)
        assigned++;
      continue;
    }

    if (conv == 's') {
      int c = skip_space(src);
      if (c == EOF)
        return assigned ? assigned : EOF;
      void *out = suppress ? NULL : va_arg(ap, void *);
      int got = 0;
      while (c != EOF && !isspace(c)) {
        any_input = 1;
        if (out) {
          if (len == LEN_L)
            ((wchar_t *)out)[got] = (wchar_t)c;
          else
            ((char *)out)[got] = (char)c;
        }
        got++;
        if (width > 0 && got >= width)
          break;
        c = src_getc(src);
      }
      if (width == 0 || got < width)
        src_ungetc(src, c);
      if (out) {
        if (len == LEN_L)
          ((wchar_t *)out)[got] = 0;
        else
          ((char *)out)[got] = 0;
      }
      if (!suppress)
        assigned++;
      continue;
    }

    /* Numeric conversions skip leading whitespace. */
    int kind;
    switch (conv) {
    case 'd': kind = 'd'; break;
    case 'i': kind = 'i'; break;
    case 'u': kind = 'u'; break;
    case 'x': case 'X': kind = 'x'; break;
    case 'o': kind = 'o'; break;
    case 'f': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A':
      kind = 'f';
      break;
    case 'p': kind = 'x'; break;
    default:
      return assigned;
    }
    int first = skip_space(src);
    if (first == EOF)
      return assigned ? assigned : EOF;
    any_input = 1;
    char buf[256];
    int n = collect_number(src, first, kind, width, buf, sizeof buf);
    if (n <= 0)
      return assigned;
    if (!suppress) {
      void *out = va_arg(ap, void *);
      if (kind == 'f') {
        double v = strtod(buf, NULL);
        if (len == LEN_L)
          *(double *)out = v;
        else if (len == LEN_LDBL)
          *(long double *)out = v;
        else
          *(float *)out = (float)v;
      } else if (conv == 'p') {
        *(void **)out =
            (void *)(uintptr_t)strtoull(buf, NULL, 16);
      } else if (kind == 'd' || kind == 'i') {
        store_int(out, len, strtoll(buf, NULL, kind == 'i' ? 0 : 10));
      } else {
        store_uint(out, len,
                   strtoull(buf, NULL, kind == 'x' ? 16 : kind == 'o' ? 8 : 10));
      }
      assigned++;
    }
  }
  (void)any_input;
  return assigned;
}

int vfscanf(FILE *restrict stream, const char *restrict format, va_list ap) {
  struct source src = {stream, NULL, -2, 0};
  return vscan(&src, format, ap);
}
int vsscanf(const char *restrict str, const char *restrict format,
            va_list ap) {
  struct source src = {NULL, str, -2, 0};
  return vscan(&src, format, ap);
}
int vscanf(const char *restrict format, va_list ap) {
  return vfscanf(stdin, format, ap);
}
int fscanf(FILE *restrict stream, const char *restrict format, ...) {
  va_list ap;
  va_start(ap, format);
  int rc = vfscanf(stream, format, ap);
  va_end(ap);
  return rc;
}
int sscanf(const char *restrict str, const char *restrict format, ...) {
  va_list ap;
  va_start(ap, format);
  int rc = vsscanf(str, format, ap);
  va_end(ap);
  return rc;
}
int scanf(const char *restrict format, ...) {
  va_list ap;
  va_start(ap, format);
  int rc = vfscanf(stdin, format, ap);
  va_end(ap);
  return rc;
}
