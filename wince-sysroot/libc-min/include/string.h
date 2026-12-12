/*===-- string.h - WinCE minimal libc (Phase 1b) ------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_STRING_H
#define _WINCE_LIBCMIN_STRING_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void *memcpy(void *__restrict__ dest, const void *__restrict__ src, size_t n);
void *memmove(void *dest, const void *src, size_t n);
void *memset(void *s, int c, size_t n);
int memcmp(const void *s1, const void *s2, size_t n);
void *memchr(const void *s, int c, size_t n);

size_t strlen(const char *s);
size_t strnlen(const char *s, size_t maxlen);
char *strcpy(char *__restrict__ dest, const char *__restrict__ src);
char *strncpy(char *__restrict__ dest, const char *__restrict__ src, size_t n);
char *strcat(char *__restrict__ dest, const char *__restrict__ src);
char *strncat(char *__restrict__ dest, const char *__restrict__ src, size_t n);
int strcmp(const char *s1, const char *s2);
int strncmp(const char *s1, const char *s2, size_t n);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
char *strstr(const char *haystack, const char *needle);
char *strdup(const char *s);
char *strndup(const char *s, size_t n);
char *strerror(int errnum);
int strerror_r(int errnum, char *buf, size_t buflen);
char *strtok(char *__restrict__ str, const char *__restrict__ delim);
char *strtok_r(char *__restrict__ str, const char *__restrict__ delim,
               char **__restrict__ saveptr);
/* Collation is byte/code-point order in every built-in locale
 * (no UCA tailoring; see locale.h). */
int strcoll(const char *s1, const char *s2);
size_t strxfrm(char *__restrict__ dest, const char *__restrict__ src,
               size_t n);
void *memccpy(void *__restrict__ dest, const void *__restrict__ src, int c,
              size_t n);
typedef struct __wince_locale *locale_t;
int strcoll_l(const char *s1, const char *s2, locale_t locale);
size_t strxfrm_l(char *__restrict__ dest, const char *__restrict__ src,
                 size_t n, locale_t locale);
size_t strspn(const char *s, const char *accept);
size_t strcspn(const char *s, const char *reject);
char *strpbrk(const char *s, const char *accept);

/* MSVC CRT names (design/msvc.md).  Case folding is ASCII-only. */
int _stricmp(const char *s1, const char *s2);
int _strnicmp(const char *s1, const char *s2, size_t n);
int strcasecmp(const char *s1, const char *s2);
int strncasecmp(const char *s1, const char *s2, size_t n);
int _memicmp(const void *s1, const void *s2, size_t n);
char *_strdup(const char *s);
char *_strlwr(char *s);
char *_strupr(char *s);
char *_strrev(char *s);

#ifdef __cplusplus
}
#endif
#endif
