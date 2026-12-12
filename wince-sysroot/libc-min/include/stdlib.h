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
long long atoll(const char *str);
/* strtod is the device implementation (coredll @1403, see
 * coredll.def); strtof/strtold/atof wrap it in src/stdlib.c. */
double strtod(const char *__restrict__ str, char **__restrict__ endptr);
float strtof(const char *__restrict__ str, char **__restrict__ endptr);
long double strtold(const char *__restrict__ str, char **__restrict__ endptr);
double atof(const char *str);
typedef struct __wince_locale *locale_t;
double strtod_l(const char *__restrict__ str, char **__restrict__ endptr,
                locale_t locale);
float strtof_l(const char *__restrict__ str, char **__restrict__ endptr,
               locale_t locale);
long double strtold_l(const char *__restrict__ str,
                      char **__restrict__ endptr, locale_t locale);
long strtol_l(const char *__restrict__ str, char **__restrict__ endptr,
              int base, locale_t locale);
unsigned long strtoul_l(const char *__restrict__ str,
                        char **__restrict__ endptr, int base,
                        locale_t locale);
long long strtoll_l(const char *__restrict__ str,
                    char **__restrict__ endptr, int base, locale_t locale);
unsigned long long strtoull_l(const char *__restrict__ str,
                              char **__restrict__ endptr, int base,
                              locale_t locale);

/* rand/srand are the device implementations (coredll @1053/@1061).
 * rand_s (@2655) is the device CSPRNG entry point and backs
 * std::random_device (libcxx __config selects the win32-random
 * path for __WINCE__). */
int rand(void);
void srand(unsigned int seed);
typedef int errno_t;
errno_t rand_s(unsigned int *value);

void qsort(void *base, size_t nmemb, size_t size,
           int (*compar)(const void *, const void *));
void *bsearch(const void *key, const void *base, size_t nmemb, size_t size,
              int (*compar)(const void *, const void *));

/* No shell on the device: system(NULL) reports no command processor
 * (returns 0), system(cmd) fails with -1/ENOSYS. */
int system(const char *command);
/* mkstemp: template must end in "XXXXXX"; creates the file with
 * O_CREAT|O_EXCL and mode 0600, rewrites the template in place. */
int mkstemp(char *templ);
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

/* MSVC CRT names (design/msvc.md). */
#define _MAX_PATH 260
#define _MAX_DRIVE 3
#define _MAX_DIR 256
#define _MAX_FNAME 256
#define _MAX_EXT 256
char *_itoa(int value, char *buf, int radix);
char *_ltoa(long value, char *buf, int radix);
char *_ultoa(unsigned long value, char *buf, int radix);
char *_i64toa(long long value, char *buf, int radix);
char *_ui64toa(unsigned long long value, char *buf, int radix);
long long _atoi64(const char *str);
long long _strtoi64(const char *str, char **endptr, int base);
unsigned long long _strtoui64(const char *str, char **endptr, int base);
unsigned short _byteswap_ushort(unsigned short value);
unsigned long _byteswap_ulong(unsigned long value);
unsigned long long _byteswap_uint64(unsigned long long value);
void _splitpath(const char *path, char *drive, char *dir, char *fname,
                char *ext);
void _makepath(char *path, const char *drive, const char *dir,
               const char *fname, const char *ext);
char *_fullpath(char *abs_path, const char *rel_path, size_t maxlen);

#ifdef __cplusplus
}
#endif
#endif
