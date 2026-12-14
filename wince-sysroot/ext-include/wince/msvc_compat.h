/*===-- wince/msvc_compat.h - MSVC CRT name declarations ---------*- C -*-===*
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * WinCE extension header (design/libc-migration.md section 9).
 * The MSVC underscore names were declared by libc-min's
 * string.h/stdlib.h/stdio.h/wchar.h/math.h/time.h.  In an LLVM
 * libc sysroot those headers are hdrgen-generated and do not
 * declare them, so the declarations live here and <io.h> (the
 * MSVC CRT header, itself an extension header) pulls this in.
 * Signatures are copied from the libc-min headers; the
 * implementations landed at migration stage L7 (OS-layer
 * entrypoints under libc/src/<header>/wince/), closing the
 * inventory in design/libc-migration.md section 9.1.
 * In a libc-min sysroot this header is installed too and the
 * declarations simply repeat libc-min's own.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_MSVC_COMPAT_H
#define _WINCE_MSVC_COMPAT_H

#include <setjmp.h> /* jmp_buf for _setjmp/_longjmp */
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>    /* FILE for _fileno */
#include <sys/stat.h> /* struct stat for _stat/_fstat */
#include <wchar.h>    /* wchar_t */

#ifdef __cplusplus
extern "C" {
#endif

/* string.h names */
int _stricmp(const char *s1, const char *s2);
int _strnicmp(const char *s1, const char *s2, size_t n);
int strcasecmp(const char *s1, const char *s2);
int strncasecmp(const char *s1, const char *s2, size_t n);
int _memicmp(const void *s1, const void *s2, size_t n);
char *_strdup(const char *s);
char *_strlwr(char *s);
char *_strupr(char *s);
char *_strrev(char *s);

/* stdlib.h names */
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
/* Device CSPRNG entry point (coredll rand_s @2655).  errno_t is
 * the Annex K typedef; LLVM libc only defines it under
 * LIBC_HAS_ANNEX_K, so provide it here when absent. */
#ifndef _WINCE_ERRNO_T_DEFINED
#define _WINCE_ERRNO_T_DEFINED
typedef int errno_t;
#endif
errno_t rand_s(unsigned int *value);
unsigned long _byteswap_ulong(unsigned long value);
unsigned long long _byteswap_uint64(unsigned long long value);
void _splitpath(const char *path, char *drive, char *dir, char *fname,
                char *ext);
void _makepath(char *path, const char *drive, const char *dir,
               const char *fname, const char *ext);
char *_fullpath(char *abs_path, const char *rel_path, size_t maxlen);

/* stdio.h names: _snprintf/_vsnprintf keep MSVC truncation
 * semantics (-1 and no NUL termination when output does not fit). */
int _snprintf(char *__restrict__ str, size_t count,
              const char *__restrict__ format, ...);
int _vsnprintf(char *__restrict__ str, size_t count,
               const char *__restrict__ format, va_list ap);
int _fileno(FILE *stream);

/* wchar.h names */
int _wcsicmp(const wchar_t *s1, const wchar_t *s2);
int _wcsnicmp(const wchar_t *s1, const wchar_t *s2, size_t n);
wchar_t *_wcsdup(const wchar_t *s);
wchar_t *_wcslwr(wchar_t *s);
wchar_t *_wcsupr(wchar_t *s);

/* math.h names */
#define _FPCLASS_SNAN 0x0001
#define _FPCLASS_QNAN 0x0002
#define _FPCLASS_NINF 0x0004
#define _FPCLASS_NN 0x0008
#define _FPCLASS_ND 0x0010
#define _FPCLASS_NZ 0x0020
#define _FPCLASS_PZ 0x0040
#define _FPCLASS_PD 0x0080
#define _FPCLASS_PN 0x0100
#define _FPCLASS_PINF 0x0200
int _finite(double x);
int _isnan(double x);
int _fpclass(double x);
double _hypot(double x, double y);
double _copysign(double x, double y);
double _chgsign(double x);
double _scalb(double x, long n);
double _logb(double x);
double _nextafter(double x, double y);

/* sys/stat.h names: our struct stat layout, NOT the MSVC
 * struct _stat layout (design/msvc.md). */
int _stat(const char *path, struct stat *buf);
int _fstat(int fd, struct stat *buf);

/* setjmp.h names */
__attribute__((returns_twice)) int _setjmp(jmp_buf env);
__attribute__((noreturn)) void _longjmp(jmp_buf env, int val);

/* time.h names */
extern char *tzname[2];
extern long timezone;
extern int daylight;
extern long _timezone;
extern int _daylight;
extern char *_tzname[2];
void _tzset(void);
char *_strdate(char *buf); /* "MM/DD/YY", buf >= 9 bytes */
char *_strtime(char *buf); /* "HH:MM:SS", buf >= 9 bytes */

#ifdef __cplusplus
}
#endif
#endif
