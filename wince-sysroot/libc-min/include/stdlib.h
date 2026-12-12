/*===-- stdlib.h - WinCE minimal libc (Phase 1b) ------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Superset of the bootstrap wince-sysroot/include/stdlib.h; when
 * libc-min is in use its include/ directory comes first. LLVM libc
 * headers replace both in Phase 1c.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_STDLIB_H
#define _WINCE_LIBCMIN_STDLIB_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
#define RAND_MAX 0x7fffffff

void *malloc(size_t size);
void *calloc(size_t nmemb, size_t size);
void *realloc(void *ptr, size_t size);
void free(void *ptr);
void *aligned_alloc(size_t alignment, size_t size);
int posix_memalign(void **memptr, size_t alignment, size_t size);

__attribute__((noreturn)) void abort(void);
__attribute__((noreturn)) void exit(int status);
__attribute__((noreturn)) void _Exit(int status);
int atexit(void (*func)(void));

/* Itanium C++ ABI registration, same list as atexit (src/atexit.c). */
int __cxa_atexit(void (*func)(void *), void *arg, void *dso_handle);
extern void *__dso_handle;

char *getenv(const char *name);
int setenv(const char *name, const char *value, int overwrite);
int unsetenv(const char *name);
extern char **environ;

int atoi(const char *str);
long atol(const char *str);
long strtol(const char *__restrict__ str, char **__restrict__ endptr, int base);
unsigned long strtoul(const char *__restrict__ str, char **__restrict__ endptr,
                      int base);
long long strtoll(const char *__restrict__ str, char **__restrict__ endptr, int base);
unsigned long long strtoull(const char *__restrict__ str, char **__restrict__ endptr,
                            int base);
int abs(int j);
long labs(long j);
long long llabs(long long j);

/* Required by libc++'s <stdlib.h> wrapper (Phase 1d-5). */
typedef struct {
  int quot;
  int rem;
} div_t;
typedef struct {
  long quot;
  long rem;
} ldiv_t;
typedef struct {
  long long quot;
  long long rem;
} lldiv_t;
div_t div(int numer, int denom);
ldiv_t ldiv(long numer, long denom);
lldiv_t lldiv(long long numer, long long denom);

#ifdef __cplusplus
}
#endif
#endif
