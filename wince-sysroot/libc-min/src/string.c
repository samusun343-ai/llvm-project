/*===-- string.c - string/memory functions ------------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Correctness-first byte loops. Must be compiled with -fno-builtin so
 * the compiler does not turn these loops into calls to themselves.
 * Performance versions come from LLVM libc in Phase 1c (its string
 * entry points are OS-independent); compiler-generated __aeabi_mem*
 * calls are served by compiler-rt builtins, not by this file, so
 * there is no double definition.
 *
 *===----------------------------------------------------------------------===*/

#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

void *memcpy(void *restrict dest, const void *restrict src, size_t n) {
  unsigned char *d = (unsigned char *)dest;
  const unsigned char *s = (const unsigned char *)src;
  for (size_t i = 0; i < n; ++i)
    d[i] = s[i];
  return dest;
}

void *memmove(void *dest, const void *src, size_t n) {
  unsigned char *d = (unsigned char *)dest;
  const unsigned char *s = (const unsigned char *)src;
  if (d < s) {
    for (size_t i = 0; i < n; ++i)
      d[i] = s[i];
  } else {
    for (size_t i = n; i > 0; --i)
      d[i - 1] = s[i - 1];
  }
  return dest;
}

void *memset(void *s, int c, size_t n) {
  unsigned char *d = (unsigned char *)s;
  for (size_t i = 0; i < n; ++i)
    d[i] = (unsigned char)c;
  return s;
}

int memcmp(const void *s1, const void *s2, size_t n) {
  const unsigned char *a = (const unsigned char *)s1;
  const unsigned char *b = (const unsigned char *)s2;
  for (size_t i = 0; i < n; ++i)
    if (a[i] != b[i])
      return (int)a[i] - (int)b[i];
  return 0;
}

void *memchr(const void *s, int c, size_t n) {
  const unsigned char *p = (const unsigned char *)s;
  for (size_t i = 0; i < n; ++i)
    if (p[i] == (unsigned char)c)
      return (void *)(p + i);
  return NULL;
}

size_t strlen(const char *s) {
  size_t n = 0;
  while (s[n] != '\0')
    ++n;
  return n;
}

size_t strnlen(const char *s, size_t maxlen) {
  size_t n = 0;
  while (n < maxlen && s[n] != '\0')
    ++n;
  return n;
}

char *strcpy(char *restrict dest, const char *restrict src) {
  size_t i = 0;
  while ((dest[i] = src[i]) != '\0')
    ++i;
  return dest;
}

char *strncpy(char *restrict dest, const char *restrict src, size_t n) {
  size_t i = 0;
  for (; i < n && src[i] != '\0'; ++i)
    dest[i] = src[i];
  for (; i < n; ++i)
    dest[i] = '\0';
  return dest;
}

char *strcat(char *restrict dest, const char *restrict src) {
  strcpy(dest + strlen(dest), src);
  return dest;
}

char *strncat(char *restrict dest, const char *restrict src, size_t n) {
  size_t dlen = strlen(dest);
  size_t i = 0;
  for (; i < n && src[i] != '\0'; ++i)
    dest[dlen + i] = src[i];
  dest[dlen + i] = '\0';
  return dest;
}

int strcmp(const char *s1, const char *s2) {
  const unsigned char *a = (const unsigned char *)s1;
  const unsigned char *b = (const unsigned char *)s2;
  while (*a != 0 && *a == *b) {
    ++a;
    ++b;
  }
  return (int)*a - (int)*b;
}

int strncmp(const char *s1, const char *s2, size_t n) {
  const unsigned char *a = (const unsigned char *)s1;
  const unsigned char *b = (const unsigned char *)s2;
  for (size_t i = 0; i < n; ++i) {
    if (a[i] != b[i] || a[i] == 0)
      return (int)a[i] - (int)b[i];
  }
  return 0;
}

char *strchr(const char *s, int c) {
  for (;; ++s) {
    if (*s == (char)c)
      return (char *)s;
    if (*s == '\0')
      return NULL;
  }
}

char *strrchr(const char *s, int c) {
  const char *last = NULL;
  for (;; ++s) {
    if (*s == (char)c)
      last = s;
    if (*s == '\0')
      return (char *)last;
  }
}

char *strstr(const char *haystack, const char *needle) {
  if (*needle == '\0')
    return (char *)haystack;
  size_t nlen = strlen(needle);
  for (const char *p = haystack; *p != '\0'; ++p)
    if (strncmp(p, needle, nlen) == 0)
      return (char *)p;
  return NULL;
}

char *strdup(const char *s) {
  size_t n = strlen(s) + 1;
  char *p = (char *)malloc(n);
  if (p != NULL)
    memcpy(p, s, n);
  return p;
}

char *strndup(const char *s, size_t n) {
  size_t len = strnlen(s, n);
  char *p = (char *)malloc(len + 1);
  if (p != NULL) {
    memcpy(p, s, len);
    p[len] = '\0';
  }
  return p;
}

size_t strspn(const char *s, const char *accept) {
  size_t n = 0;
  while (s[n] != '\0' && strchr(accept, s[n]) != NULL)
    ++n;
  return n;
}

size_t strcspn(const char *s, const char *reject) {
  size_t n = 0;
  while (s[n] != '\0' && strchr(reject, s[n]) == NULL)
    ++n;
  return n;
}

char *strpbrk(const char *s, const char *accept) {
  for (; *s != '\0'; ++s)
    if (strchr(accept, *s) != NULL)
      return (char *)s;
  return NULL;
}

char *strerror(int errnum) {
  /* Static strings only; strerror_r arrives with LLVM libc. */
  switch (errnum) {
  case 0: return "Success";
  case 1: return "Operation not permitted";
  case 2: return "No such file or directory";
  case 5: return "Input/output error";
  case 9: return "Bad file descriptor";
  case 11: return "Resource temporarily unavailable";
  case 12: return "Cannot allocate memory";
  case 13: return "Permission denied";
  case 17: return "File exists";
  case 20: return "Not a directory";
  case 21: return "Is a directory";
  case 22: return "Invalid argument";
  case 24: return "Too many open files";
  case 28: return "No space left on device";
  case 32: return "Broken pipe";
  case 36: return "File name too long";
  case 38: return "Function not implemented";
  case 39: return "Directory not empty";
  default: return "Unknown error";
  }
}

int strerror_r(int errnum, char *buf, size_t buflen) {
  const char *msg = strerror(errnum);
  size_t len = strlen(msg);
  if (buflen == 0)
    return ERANGE;
  if (len >= buflen) {
    memcpy(buf, msg, buflen - 1);
    buf[buflen - 1] = 0;
    return ERANGE;
  }
  memcpy(buf, msg, len + 1);
  return 0;
}

char *strtok_r(char *restrict str, const char *restrict delim,
               char **restrict saveptr) {
  char *p = str ? str : *saveptr;
  if (!p)
    return NULL;
  p += strspn(p, delim);
  if (*p == 0) {
    *saveptr = p;
    return NULL;
  }
  char *token = p;
  p += strcspn(p, delim);
  if (*p)
    *p++ = 0;
  *saveptr = p;
  return token;
}
char *strtok(char *restrict str, const char *restrict delim) {
  static char *save;
  return strtok_r(str, delim, &save);
}

int strcoll(const char *s1, const char *s2) { return strcmp(s1, s2); }
size_t strxfrm(char *restrict dest, const char *restrict src, size_t n) {
  size_t len = strlen(src);
  if (n > 0) {
    size_t copy = len < n - 1 ? len : n - 1;
    memcpy(dest, src, copy);
    dest[copy] = 0;
  }
  return len;
}

void *memccpy(void *restrict dest, const void *restrict src, int c,
              size_t n) {
  unsigned char *d = dest;
  const unsigned char *s = src;
  for (size_t i = 0; i < n; i++) {
    d[i] = s[i];
    if (s[i] == (unsigned char)c)
      return d + i + 1;
  }
  return NULL;
}

/* --- MSVC CRT names (design/msvc.md) --- */
/* Case folding is ASCII-only, matching the C-locale behaviour of
 * the rest of this libc; bytes >= 0x80 compare as themselves. */

static int ascii_lower(int c) {
  return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

int _stricmp(const char *s1, const char *s2) {
  const unsigned char *a = (const unsigned char *)s1;
  const unsigned char *b = (const unsigned char *)s2;
  for (;;) {
    int ca = ascii_lower(*a);
    int cb = ascii_lower(*b);
    if (ca != cb)
      return ca - cb;
    if (*a == 0)
      return 0;
    a++;
    b++;
  }
}

int _strnicmp(const char *s1, const char *s2, size_t n) {
  const unsigned char *a = (const unsigned char *)s1;
  const unsigned char *b = (const unsigned char *)s2;
  for (size_t i = 0; i < n; i++) {
    int ca = ascii_lower(a[i]);
    int cb = ascii_lower(b[i]);
    if (ca != cb)
      return ca - cb;
    if (a[i] == 0)
      return 0;
  }
  return 0;
}

int strcasecmp(const char *s1, const char *s2) { return _stricmp(s1, s2); }
int strncasecmp(const char *s1, const char *s2, size_t n) {
  return _strnicmp(s1, s2, n);
}

int _memicmp(const void *s1, const void *s2, size_t n) {
  const unsigned char *a = (const unsigned char *)s1;
  const unsigned char *b = (const unsigned char *)s2;
  for (size_t i = 0; i < n; i++) {
    int ca = ascii_lower(a[i]);
    int cb = ascii_lower(b[i]);
    if (ca != cb)
      return ca - cb;
  }
  return 0;
}

char *_strdup(const char *s) { return strdup(s); }

char *_strlwr(char *s) {
  for (char *p = s; *p; p++)
    if (*p >= 'A' && *p <= 'Z')
      *p = (char)(*p + ('a' - 'A'));
  return s;
}

char *_strupr(char *s) {
  for (char *p = s; *p; p++)
    if (*p >= 'a' && *p <= 'z')
      *p = (char)(*p - ('a' - 'A'));
  return s;
}

char *_strrev(char *s) {
  size_t len = strlen(s);
  for (size_t i = 0; i < len / 2; i++) {
    char tmp = s[i];
    s[i] = s[len - 1 - i];
    s[len - 1 - i] = tmp;
  }
  return s;
}
