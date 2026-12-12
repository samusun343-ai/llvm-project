/*===-- stdio.c - minimal stdio over the fd layer -----------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Enough for hello-world, argv/atexit tests and QEMU result files:
 * fopen/fclose/fread/fwrite/fseek/ftell, fputc/fputs/puts, and a
 * printf family supporting %d %i %u %x %X %o %c %s %p %% with
 * l/ll/z length modifiers, width, '-' and '0' flags and precision for
 * strings/integers. No floating point (%f prints as unsupported marker
 * rather than garbage), no scanf. LLVM libc replaces this in Phase 1c.
 *
 * Write buffering: 512 bytes per FILE, flushed on fclose/fflush/exit
 * and when full. stderr is unbuffered. Reads are unbuffered except a
 * one-byte pushback is NOT provided (fgetc reads one byte at a time).
 *
 *===----------------------------------------------------------------------===*/

#include "libc_internal.h"

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FILE_BUFSIZE 512

struct _WINCE_FILE {
  int fd;
  int eof;
  int error;
  int unbuffered;
  size_t buf_len;
  char buf[FILE_BUFSIZE];
};

static struct _WINCE_FILE stdin_obj = {0, 0, 0, 1, 0, {0}};
static struct _WINCE_FILE stdout_obj = {1, 0, 0, 0, 0, {0}};
static struct _WINCE_FILE stderr_obj = {2, 0, 0, 1, 0, {0}};
FILE *stdin = &stdin_obj;
FILE *stdout = &stdout_obj;
FILE *stderr = &stderr_obj;

/* Registry of heap FILEs so exit can flush them. */
#define MAX_OPEN_FILES 32
static FILE *open_files[MAX_OPEN_FILES];

static int flush_locked(FILE *f) {
  if (f->buf_len == 0)
    return 0;
  ssize_t put = write(f->fd, f->buf, f->buf_len);
  int ok = (put == (ssize_t)f->buf_len);
  f->buf_len = 0;
  if (!ok)
    f->error = 1;
  return ok ? 0 : EOF;
}

int fflush(FILE *stream) {
  if (stream != NULL)
    return flush_locked(stream);
  int rc = 0;
  if (flush_locked(stdout) != 0)
    rc = EOF;
  if (flush_locked(stderr) != 0)
    rc = EOF;
  for (int i = 0; i < MAX_OPEN_FILES; ++i)
    if (open_files[i] != NULL && flush_locked(open_files[i]) != 0)
      rc = EOF;
  return rc;
}

void __wince_stdio_fini(void) { fflush(NULL); }

FILE *fopen(const char *restrict path, const char *restrict mode) {
  int flags;
  int plus = strchr(mode, '+') != NULL;
  switch (mode[0]) {
  case 'r':
    flags = plus ? O_RDWR : O_RDONLY;
    break;
  case 'w':
    flags = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
    break;
  case 'a':
    flags = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
    break;
  default:
    errno = EINVAL;
    return NULL;
  }
  int fd = open(path, flags);
  if (fd < 0)
    return NULL;
  FILE *f = (FILE *)calloc(1, sizeof(FILE));
  if (f == NULL) {
    close(fd);
    errno = ENOMEM;
    return NULL;
  }
  f->fd = fd;
  for (int i = 0; i < MAX_OPEN_FILES; ++i)
    if (open_files[i] == NULL) {
      open_files[i] = f;
      break;
    }
  return f;
}

int fclose(FILE *stream) {
  if (stream == NULL) {
    errno = EBADF;
    return EOF;
  }
  int rc = flush_locked(stream);
  if (close(stream->fd) != 0)
    rc = EOF;
  for (int i = 0; i < MAX_OPEN_FILES; ++i)
    if (open_files[i] == stream)
      open_files[i] = NULL;
  if (stream != stdin && stream != stdout && stream != stderr)
    free(stream);
  return rc;
}

size_t fwrite(const void *restrict ptr, size_t size, size_t nmemb,
              FILE *restrict stream) {
  size_t total = size * nmemb;
  const char *p = (const char *)ptr;
  size_t done = 0;
  while (done < total) {
    if (stream->unbuffered || total - done >= FILE_BUFSIZE) {
      if (flush_locked(stream) != 0)
        break;
      ssize_t put = write(stream->fd, p + done, total - done);
      if (put <= 0) {
        stream->error = 1;
        break;
      }
      done += (size_t)put;
    } else {
      size_t room = FILE_BUFSIZE - stream->buf_len;
      size_t n = total - done < room ? total - done : room;
      memcpy(stream->buf + stream->buf_len, p + done, n);
      stream->buf_len += n;
      done += n;
      if (stream->buf_len == FILE_BUFSIZE && flush_locked(stream) != 0)
        break;
    }
  }
  return size != 0 ? done / size : 0;
}

size_t fread(void *restrict ptr, size_t size, size_t nmemb,
             FILE *restrict stream) {
  if (flush_locked(stream) != 0)
    return 0;
  size_t total = size * nmemb;
  ssize_t got = read(stream->fd, ptr, total);
  if (got < 0) {
    stream->error = 1;
    return 0;
  }
  if ((size_t)got < total)
    stream->eof = 1;
  return size != 0 ? (size_t)got / size : 0;
}

int fseek(FILE *stream, long offset, int whence) {
  if (flush_locked(stream) != 0)
    return -1;
  if (lseek(stream->fd, offset, whence) < 0)
    return -1;
  stream->eof = 0;
  return 0;
}

long ftell(FILE *stream) {
  long pos = (long)lseek(stream->fd, 0, SEEK_CUR);
  if (pos >= 0)
    pos += (long)stream->buf_len;
  return pos;
}

int feof(FILE *stream) { return stream->eof; }
int ferror(FILE *stream) { return stream->error; }
void clearerr(FILE *stream) {
  stream->eof = 0;
  stream->error = 0;
}
int fileno(FILE *stream) { return stream->fd; }

int fputc(int c, FILE *stream) {
  unsigned char ch = (unsigned char)c;
  return fwrite(&ch, 1, 1, stream) == 1 ? c : EOF;
}
int putc(int c, FILE *stream) { return fputc(c, stream); }
int putchar(int c) { return fputc(c, stdout); }

int fputs(const char *restrict s, FILE *restrict stream) {
  size_t len = strlen(s);
  return fwrite(s, 1, len, stream) == len ? 0 : EOF;
}

int puts(const char *s) {
  if (fputs(s, stdout) == EOF)
    return EOF;
  return fputc('\n', stdout);
}

int fgetc(FILE *stream) {
  unsigned char ch;
  ssize_t got = read(stream->fd, &ch, 1);
  if (got == 0) {
    stream->eof = 1;
    return EOF;
  }
  if (got < 0) {
    stream->error = 1;
    return EOF;
  }
  return ch;
}
int getc(FILE *stream) { return fgetc(stream); }
int getchar(void) { return fgetc(stdin); }

char *fgets(char *restrict s, int size, FILE *restrict stream) {
  if (size <= 0)
    return NULL;
  int i = 0;
  while (i < size - 1) {
    int c = fgetc(stream);
    if (c == EOF)
      break;
    s[i++] = (char)c;
    if (c == '\n')
      break;
  }
  if (i == 0)
    return NULL;
  s[i] = '\0';
  return s;
}

int remove(const char *path) { return unlink(path); }

int rename(const char *oldpath, const char *newpath) {
  uint16_t *wide_old = __wince_path_to_utf16(oldpath);
  if (wide_old == NULL)
    return -1;
  uint16_t *wide_new = __wince_path_to_utf16(newpath);
  if (wide_new == NULL) {
    free(wide_old);
    return -1;
  }
  BOOL ok = MoveFileW(wide_old, wide_new);
  free(wide_old);
  free(wide_new);
  return ok ? 0 : __wince_set_errno_from_last_error();
}

void perror(const char *s) {
  if (s != NULL && s[0] != '\0') {
    fputs(s, stderr);
    fputs(": ", stderr);
  }
  fputs(strerror(errno), stderr);
  fputc('\n', stderr);
}

/* --- printf family --- */

struct sink {
  FILE *file;   /* or NULL for string sink */
  char *str;
  size_t cap;   /* string capacity including NUL */
  size_t len;   /* would-be length (snprintf semantics) */
};

static void sink_putc(struct sink *s, char c) {
  if (s->file != NULL) {
    if (fputc((unsigned char)c, s->file) != EOF)
      s->len++;
    return;
  }
  if (s->cap > 0 && s->len < s->cap - 1)
    s->str[s->len] = c;
  s->len++;
}

static void sink_write(struct sink *s, const char *p, size_t n) {
  for (size_t i = 0; i < n; ++i)
    sink_putc(s, p[i]);
}

static void sink_pad(struct sink *s, char c, int count) {
  while (count-- > 0)
    sink_putc(s, c);
}

static int format_int(struct sink *s, unsigned long long value, int negative,
                      int base, int upper, int width, int left, int zero,
                      int precision, const char *prefix) {
  char digits[32];
  int nd = 0;
  if (value == 0 && precision != 0)
    digits[nd++] = '0';
  while (value != 0) {
    unsigned d = (unsigned)(value % (unsigned)base);
    digits[nd++] = (char)(d < 10 ? '0' + d : (upper ? 'A' : 'a') + d - 10);
    value /= (unsigned)base;
  }
  int zeros = precision > nd ? precision - nd : 0;
  int prefix_len = (int)strlen(prefix) + (negative ? 1 : 0);
  int body = prefix_len + zeros + nd;
  int pad = width > body ? width - body : 0;
  if (!left && !zero)
    sink_pad(s, ' ', pad);
  if (negative)
    sink_putc(s, '-');
  sink_write(s, prefix, strlen(prefix));
  if (!left && zero && precision < 0)
    sink_pad(s, '0', pad);
  sink_pad(s, '0', zeros);
  for (int i = nd - 1; i >= 0; --i)
    sink_putc(s, digits[i]);
  if (left)
    sink_pad(s, ' ', pad);
  return 0;
}

static int vformat(struct sink *s, const char *fmt, va_list ap) {
  size_t start_len = s->len;
  for (const char *p = fmt; *p != '\0'; ++p) {
    if (*p != '%') {
      sink_putc(s, *p);
      continue;
    }
    ++p;
    if (*p == '%') {
      sink_putc(s, '%');
      continue;
    }
    int left = 0, zero = 0, plus = 0, space = 0, alt = 0;
    for (;; ++p) {
      if (*p == '-')
        left = 1;
      else if (*p == '0')
        zero = 1;
      else if (*p == '+')
        plus = 1;
      else if (*p == ' ')
        space = 1;
      else if (*p == '#')
        alt = 1;
      else
        break;
    }
    int width = 0;
    if (*p == '*') {
      width = va_arg(ap, int);
      ++p;
      if (width < 0) {
        left = 1;
        width = -width;
      }
    } else {
      while (*p >= '0' && *p <= '9')
        width = width * 10 + (*p++ - '0');
    }
    int precision = -1;
    if (*p == '.') {
      ++p;
      precision = 0;
      if (*p == '*') {
        precision = va_arg(ap, int);
        ++p;
      } else {
        while (*p >= '0' && *p <= '9')
          precision = precision * 10 + (*p++ - '0');
      }
    }
    int length = 0; /* 1=l 2=ll 3=z/t */
    if (*p == 'l') {
      length = 1;
      ++p;
      if (*p == 'l') {
        length = 2;
        ++p;
      }
    } else if (*p == 'z' || *p == 't' || *p == 'j') {
      length = 3;
      ++p;
    } else if (*p == 'h') {
      ++p;
      if (*p == 'h')
        ++p;
    }
    char conv = *p;
    if (conv == '\0')
      break;
    switch (conv) {
    case 'd':
    case 'i': {
      long long v = length == 2   ? va_arg(ap, long long)
                    : length == 1 ? va_arg(ap, long)
                    : length == 3 ? (long long)va_arg(ap, ptrdiff_t)
                                  : va_arg(ap, int);
      int negative = v < 0;
      unsigned long long uv =
          negative ? (unsigned long long)(-(v + 1)) + 1u
                   : (unsigned long long)v;
      const char *prefix = negative ? "" : plus ? "+" : space ? " " : "";
      format_int(s, uv, negative, 10, 0, width, left, zero, precision,
                 prefix);
      break;
    }
    case 'u':
    case 'x':
    case 'X':
    case 'o': {
      unsigned long long v =
          length == 2   ? va_arg(ap, unsigned long long)
          : length == 1 ? va_arg(ap, unsigned long)
          : length == 3 ? (unsigned long long)va_arg(ap, size_t)
                        : va_arg(ap, unsigned int);
      int base = conv == 'u' ? 10 : conv == 'o' ? 8 : 16;
      const char *prefix =
          alt && conv == 'x' ? "0x" : alt && conv == 'X' ? "0X" : "";
      format_int(s, v, 0, base, conv == 'X', width, left, zero, precision,
                 prefix);
      break;
    }
    case 'p': {
      void *ptr = va_arg(ap, void *);
      if (ptr == NULL) {
        sink_write(s, "(nil)", 5);
      } else {
        format_int(s, (unsigned long long)(uintptr_t)ptr, 0, 16, 0, width,
                   left, zero, precision, "0x");
      }
      break;
    }
    case 'c': {
      char ch = (char)va_arg(ap, int);
      if (!left)
        sink_pad(s, ' ', width - 1);
      sink_putc(s, ch);
      if (left)
        sink_pad(s, ' ', width - 1);
      break;
    }
    case 's': {
      const char *str = va_arg(ap, const char *);
      if (str == NULL)
        str = "(null)";
      size_t len = precision >= 0 ? strnlen(str, (size_t)precision)
                                  : strlen(str);
      int pad = width > (int)len ? width - (int)len : 0;
      if (!left)
        sink_pad(s, ' ', pad);
      sink_write(s, str, len);
      if (left)
        sink_pad(s, ' ', pad);
      break;
    }
    default:
      /* Unsupported (including %f): emit literally, consume nothing.
       * Deliberately visible instead of silently wrong. */
      sink_putc(s, '%');
      sink_putc(s, conv);
      break;
    }
  }
  return (int)(s->len - start_len);
}

int vfprintf(FILE *restrict stream, const char *restrict format, va_list ap) {
  struct sink s = {stream, NULL, 0, 0};
  return vformat(&s, format, ap);
}

int fprintf(FILE *restrict stream, const char *restrict format, ...) {
  va_list ap;
  va_start(ap, format);
  int rc = vfprintf(stream, format, ap);
  va_end(ap);
  return rc;
}

int vprintf(const char *restrict format, va_list ap) {
  return vfprintf(stdout, format, ap);
}

int printf(const char *restrict format, ...) {
  va_list ap;
  va_start(ap, format);
  int rc = vfprintf(stdout, format, ap);
  va_end(ap);
  return rc;
}

int vsnprintf(char *restrict str, size_t size, const char *restrict format,
              va_list ap) {
  struct sink s = {NULL, str, size, 0};
  int rc = vformat(&s, format, ap);
  if (size > 0)
    str[s.len < size ? s.len : size - 1] = '\0';
  return rc;
}

int snprintf(char *restrict str, size_t size, const char *restrict format,
             ...) {
  va_list ap;
  va_start(ap, format);
  int rc = vsnprintf(str, size, format, ap);
  va_end(ap);
  return rc;
}

int vsprintf(char *restrict str, const char *restrict format, va_list ap) {
  return vsnprintf(str, (size_t)-1, format, ap);
}

int sprintf(char *restrict str, const char *restrict format, ...) {
  va_list ap;
  va_start(ap, format);
  int rc = vsprintf(str, format, ap);
  va_end(ap);
  return rc;
}
