/*===-- stdio.h - WinCE minimal libc (Phase 1b) -------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Minimal stdio over the fd layer (src/file.c). stdin reads EOF,
 * stdout/stderr go to OutputDebugStringW unless redirected to a file
 * with __wince_stdio_set_file() (the QEMU result-file mechanism).
 * No buffering beyond a small per-FILE write buffer.  Phase 3a
 * added the scanf family (src/scanf.c), %f/%e/%g/%a formatting,
 * ungetc pushback and wide stdio (see wchar.h).
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_STDIO_H
#define _WINCE_LIBCMIN_STDIO_H

#include <stdarg.h>
#include <stddef.h>
#include <sys/types.h> /* off_t for fseeko/ftello */

/* FILE stays outside extern "C": libc++'s <cstdio>/<cwchar> both do
 * using ::FILE, which conflicts for a C-linkage typedef. */
typedef struct _WINCE_FILE FILE;

#ifdef __cplusplus
extern "C" {
#endif

extern FILE *stdin;
extern FILE *stdout;
extern FILE *stderr;

#define EOF (-1)
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define FILENAME_MAX 1024
#define FOPEN_MAX 256 /* registry size in src/stdio.c */
#define BUFSIZ 512
#define L_tmpnam 64
#define TMP_MAX 10000
#define _IOFBF 0
#define _IOLBF 1
#define _IONBF 2

typedef long fpos_t;

FILE *fopen(const char *__restrict__ path, const char *__restrict__ mode);
int fclose(FILE *stream);
size_t fread(void *__restrict__ ptr, size_t size, size_t nmemb,
             FILE *__restrict__ stream);
size_t fwrite(const void *__restrict__ ptr, size_t size, size_t nmemb,
              FILE *__restrict__ stream);
int fseek(FILE *stream, long offset, int whence);
long ftell(FILE *stream);
/* Phase 2c: std::filesystem copy_file opens an fd then fdopens it,
 * and fstream seeks with 64-bit offsets. */
FILE *fdopen(int fd, const char *mode);
int fseeko(FILE *stream, off_t offset, int whence);
off_t ftello(FILE *stream);
int fflush(FILE *stream);
int feof(FILE *stream);
int ferror(FILE *stream);
void clearerr(FILE *stream);
int fileno(FILE *stream);

int fgetc(FILE *stream);
int getc(FILE *stream);
int getchar(void);
int fputc(int c, FILE *stream);
int putc(int c, FILE *stream);
int putchar(int c);
int fputs(const char *__restrict__ s, FILE *__restrict__ stream);
int puts(const char *s);
char *fgets(char *__restrict__ s, int size, FILE *__restrict__ stream);

int printf(const char *__restrict__ format, ...);
int fprintf(FILE *__restrict__ stream, const char *__restrict__ format, ...);
int sprintf(char *__restrict__ str, const char *__restrict__ format, ...);
int snprintf(char *__restrict__ str, size_t size, const char *__restrict__ format,
             ...);
int vprintf(const char *__restrict__ format, va_list ap);
int vfprintf(FILE *__restrict__ stream, const char *__restrict__ format, va_list ap);
int vsprintf(char *__restrict__ str, const char *__restrict__ format, va_list ap);
int vsnprintf(char *__restrict__ str, size_t size, const char *__restrict__ format,
              va_list ap);

int remove(const char *path);
int rename(const char *oldpath, const char *newpath);
void perror(const char *s);

int ungetc(int c, FILE *stream);
void rewind(FILE *stream);
int fgetpos(FILE *__restrict__ stream, fpos_t *__restrict__ pos);
int fsetpos(FILE *stream, const fpos_t *pos);
FILE *freopen(const char *__restrict__ path, const char *__restrict__ mode,
              FILE *__restrict__ stream);
void setbuf(FILE *__restrict__ stream, char *__restrict__ buf);
int setvbuf(FILE *__restrict__ stream, char *__restrict__ buf, int mode,
            size_t size);
char *tmpnam(char *s);
FILE *tmpfile(void);

/* scanf family (src/scanf.c). */
int scanf(const char *__restrict__ format, ...);
int fscanf(FILE *__restrict__ stream, const char *__restrict__ format, ...);
int sscanf(const char *__restrict__ str, const char *__restrict__ format,
           ...);
int vscanf(const char *__restrict__ format, va_list ap);
int vfscanf(FILE *__restrict__ stream, const char *__restrict__ format,
            va_list ap);
int vsscanf(const char *__restrict__ str, const char *__restrict__ format,
            va_list ap);
/* No shell / child processes: popen always fails with ENOSYS
 * (same contract as system(), src/stdlib.c).  The unlocked stdio
 * entry points are the plain ones and flockfile is a no-op: the
 * stdio layer is unthreaded by design (libc-min README), so there
 * is no per-FILE lock to take yet. */
FILE *popen(const char *command, const char *mode);
int pclose(FILE *stream);
int getc_unlocked(FILE *stream);
int putc_unlocked(int c, FILE *stream);
int getchar_unlocked(void);
int putchar_unlocked(int c);
void flockfile(FILE *stream);
int ftrylockfile(FILE *stream);
void funlockfile(FILE *stream);
int asprintf(char **__restrict__ strp, const char *__restrict__ format, ...);
int vasprintf(char **__restrict__ strp, const char *__restrict__ format,
              va_list ap);

/* MSVC CRT names (design/msvc.md).  _snprintf/_vsnprintf keep
 * MSVC truncation semantics: -1 return and no NUL termination
 * when the output does not fit. */
int _snprintf(char *__restrict__ str, size_t count,
              const char *__restrict__ format, ...);
int _vsnprintf(char *__restrict__ str, size_t count,
               const char *__restrict__ format, va_list ap);
int _fileno(FILE *stream);

#ifdef __cplusplus
}
#endif
#endif
