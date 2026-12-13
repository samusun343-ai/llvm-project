/*===-- stdio.c - minimal stdio over the fd layer -----------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Enough for hello-world, argv/atexit tests and QEMU result files:
 * fopen/fclose/fread/fwrite/fseek/ftell, fputc/fputs/puts, and a
 * printf family supporting %d %i %u %x %X %o %c %s %p %n %% and
 * (Phase 3a) %f %F %e %E %g %G %a %A with exact decimal rounding,
 * %ls/%lc, l/ll/z/L length modifiers, width, flags and precision.
 * scanf family is in src/scanf.c.  LLVM libc replaces this in
 * Phase 1c.
 *
 * Write buffering: 512 bytes per FILE, flushed on fclose/fflush/exit
 * and when full. stderr is unbuffered. Reads are unbuffered with a
 * one-byte pushback for ungetc (fgetc reads one byte at a time).
 *
 *===----------------------------------------------------------------------===*/

#include "libc_internal.h"

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <wchar.h>

#define FILE_BUFSIZE 512

struct _WINCE_FILE {
  int fd;
  int eof;
  int error;
  int unbuffered;
  size_t buf_len;
  char buf[FILE_BUFSIZE];
  int pushback_plus1; /* 0 = none, else ungetc byte + 1 */
};

static struct _WINCE_FILE stdin_obj = {0, 0, 0, 1, 0, {0}, 0};
static struct _WINCE_FILE stdout_obj = {1, 0, 0, 0, 0, {0}, 0};
static struct _WINCE_FILE stderr_obj = {2, 0, 0, 1, 0, {0}, 0};
FILE *stdin = &stdin_obj;
FILE *stdout = &stdout_obj;
FILE *stderr = &stderr_obj;

/* Registry of heap FILEs so exit can flush them.  256 entries
 * (1 KiB of pointers) matches FOPEN_MAX; the fd table behind it
 * holds 1024 fds, so raw-fd users are not bound by this. */
#define MAX_OPEN_FILES 256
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

FILE *fdopen(int fd, const char *mode) {
  if (fd < 0 || mode == NULL ||
      (mode[0] != 'r' && mode[0] != 'w' && mode[0] != 'a')) {
    errno = EINVAL;
    return NULL;
  }
  FILE *f = (FILE *)calloc(1, sizeof(FILE));
  if (f == NULL) {
    errno = ENOMEM;
    return NULL;
  }
  f->fd = fd; /* fclose() closes the fd, per POSIX */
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
  if (stream->pushback_plus1 != 0 && total > 0) {
    ((unsigned char *)ptr)[0] = (unsigned char)(stream->pushback_plus1 - 1);
    stream->pushback_plus1 = 0;
    if (total == 1)
      return size != 0 ? 1 / size : 0;
    size_t rest = fread((char *)ptr + 1, 1, total - 1, stream);
    return size != 0 ? (rest + 1) / size : 0;
  }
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
  stream->pushback_plus1 = 0;
  return 0;
}

int fseeko(FILE *stream, off_t offset, int whence) {
  if (flush_locked(stream) != 0)
    return -1;
  if (lseek(stream->fd, offset, whence) < 0)
    return -1;
  stream->eof = 0;
  stream->pushback_plus1 = 0;
  return 0;
}

off_t ftello(FILE *stream) {
  off_t pos = lseek(stream->fd, 0, SEEK_CUR);
  if (pos >= 0) {
    pos += (off_t)stream->buf_len;
    if (stream->pushback_plus1 != 0)
      pos -= 1;
  }
  return pos;
}

long ftell(FILE *stream) {
  long pos = (long)lseek(stream->fd, 0, SEEK_CUR);
  if (pos >= 0) {
    pos += (long)stream->buf_len;
    if (stream->pushback_plus1 != 0)
      pos -= 1;
  }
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
  if (stream->pushback_plus1 != 0) {
    int c = stream->pushback_plus1 - 1;
    stream->pushback_plus1 = 0;
    return c;
  }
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

/* POSIX remove(): unlink a file, rmdir a directory. */
int remove(const char *path) {
  if (unlink(path) == 0)
    return 0;
  if (errno == EISDIR)
    return rmdir(path);
  return -1;
}

/* POSIX rename(): MoveFileW refuses to replace an existing
 * destination (and there is no MoveFileExW-with-replace entry point
 * we have confirmed on this device), so when both sides are regular
 * files the destination is deleted first and the move retried.
 * That is not atomic -- a crash between the two steps loses the
 * destination -- but it is the semantics std::filesystem::rename
 * and ordinary OSS expect.  Renaming onto an existing directory,
 * or a directory onto anything existing, still fails.
 *
 * The destination is deleted BEFORE any MoveFileW attempt, not
 * after a failed one: QEMU posix-run9 showed rename-replace
 * failing (errno=EIO, i.e. an unmapped Win32 code from the first
 * MoveFileW) while plain MoveFileW/DeleteFileW/RemoveDirectoryW
 * all worked in the std::filesystem block of the same run, so the
 * failed first MoveFileW either poisons the retry (FSD state) or
 * its error is all we ever reported.  Pre-deleting also lets each
 * step report its own error.  A missing source never triggers the
 * pre-delete, so the destination survives a doomed rename. */
static int rename_same_path(const char *a, const char *b) {
  /* The FAT volume is case-insensitive; compare ASCII-folded. */
  for (;; ++a, ++b) {
    unsigned char ca = (unsigned char)*a, cb = (unsigned char)*b;
    if (ca >= 'A' && ca <= 'Z')
      ca = (unsigned char)(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z')
      cb = (unsigned char)(cb - 'A' + 'a');
    if (ca != cb)
      return 0;
    if (ca == '\0')
      return 1;
  }
}

int rename(const char *oldpath, const char *newpath) {
  char *resolved_old = __wince_resolve_path(oldpath);
  if (resolved_old == NULL)
    return -1;
  char *resolved_new = __wince_resolve_path(newpath);
  if (resolved_new == NULL) {
    int saved = errno;
    free(resolved_old);
    errno = saved;
    return -1;
  }
  uint16_t *wide_old = __wince_resolved_to_utf16(resolved_old);
  uint16_t *wide_new = wide_old != NULL
                           ? __wince_resolved_to_utf16(resolved_new)
                           : NULL;
  if (wide_old == NULL || wide_new == NULL) {
    int saved = errno;
    free(wide_old);
    free(wide_new);
    free(resolved_old);
    free(resolved_new);
    errno = saved;
    return -1;
  }
  int same = rename_same_path(resolved_old, resolved_new);

  DWORD old_attrs = GetFileAttributesW(wide_old);
  DWORD old_err = GetLastError();
  DWORD new_attrs = GetFileAttributesW(wide_new);
  int old_is_file = old_attrs != WINCE_INVALID_FILE_ATTRIBUTES &&
                    !(old_attrs & WINCE_FILE_ATTRIBUTE_DIRECTORY);
  int new_is_file = new_attrs != WINCE_INVALID_FILE_ATTRIBUTES &&
                    !(new_attrs & WINCE_FILE_ATTRIBUTE_DIRECTORY);
  free(wide_old);
  free(wide_new);

  int rc = -1;
  int saved_errno = 0;
  if (same) {
    /* POSIX: renaming a file onto itself succeeds (and must not
     * delete it first). */
    if (old_attrs != WINCE_INVALID_FILE_ATTRIBUTES)
      rc = 0;
    else
      saved_errno = __wince_errno_from_win32(old_err);
  } else {
    if (old_is_file && new_is_file) {
      /* Replace: unlink the destination first (the helper clears
       * a read-only attribute, retries a sharing violation, and
       * rename-to-trash'es a destination this process holds open,
       * so its fds keep the old contents as POSIX requires). */
      if (__wince_unlink_resolved(resolved_new) != 0)
        saved_errno = errno;
    }
    if (saved_errno == 0) {
      if (__wince_move_file_resolved(resolved_old, resolved_new) == 0)
        rc = 0;
      else
        saved_errno = errno;
    }
  }
  free(resolved_old);
  free(resolved_new);
  if (rc != 0)
    errno = saved_errno;
  return rc;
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

/* --- floating-point formatting (%f/%e/%g/%a) ---
 * Exact decimal expansion: a finite double is m * 2^e.  For e >= 0
 * the value is the integer m<<e; for e < 0 it is (m * 5^-e) * 10^e.
 * Both are computed exactly with a base-1e9 bignum, so rounding at
 * the requested digit (round-half-even, as the current rounding
 * mode is always FE_TONEAREST here) is exact, including ties. */

#define BIGINT_LIMBS 128 /* 5^1074 needs 84 limbs; m<<971 needs 35 */
struct bigint {
  uint32_t limb[BIGINT_LIMBS]; /* little-endian, base 1e9 */
  int n;
};

static void bigint_mul_small(struct bigint *b, uint32_t mul) {
  uint64_t carry = 0;
  for (int i = 0; i < b->n; i++) {
    uint64_t cur = (uint64_t)b->limb[i] * mul + carry;
    b->limb[i] = (uint32_t)(cur % 1000000000u);
    carry = cur / 1000000000u;
  }
  while (carry) {
    b->limb[b->n++] = (uint32_t)(carry % 1000000000u);
    carry /= 1000000000u;
  }
}

/* Exact decimal digits of |x| (x finite, nonzero): digits[0] is the
 * most significant digit, value = 0.digits * 10^dec_exp, i.e. the
 * decimal point sits after dec_exp digits.  Returns digit count. */
static int double_decimal_digits(double x, char *digits, int *dec_exp) {
  uint64_t bits;
  memcpy(&bits, &x, sizeof bits);
  int exp_field = (int)((bits >> 52) & 0x7FF);
  uint64_t frac = bits & ((1ULL << 52) - 1);
  uint64_t m;
  int e;
  if (exp_field == 0) {
    m = frac;
    e = -1074;
  } else {
    m = frac | (1ULL << 52);
    e = exp_field - 1075;
  }
  struct bigint b;
  b.n = 0;
  uint64_t mm = m;
  while (mm) {
    b.limb[b.n++] = (uint32_t)(mm % 1000000000u);
    mm /= 1000000000u;
  }
  int scale10 = 0;
  if (e >= 0) {
    for (int i = 0; i < e; i++)
      bigint_mul_small(&b, 2);
  } else {
    for (int i = 0; i < -e; i++)
      bigint_mul_small(&b, 5);
    scale10 = e;
  }
  /* Emit limbs most-significant first, zero-padded to 9 digits. */
  int pos = 0;
  for (int i = b.n - 1; i >= 0; i--) {
    uint32_t limb = b.limb[i];
    char tmp[9];
    for (int j = 8; j >= 0; j--) {
      tmp[j] = (char)('0' + limb % 10);
      limb /= 10;
    }
    int start = 0;
    if (i == b.n - 1)
      while (start < 8 && tmp[start] == '0')
        start++;
    for (int j = start; j < 9; j++)
      digits[pos++] = tmp[j];
  }
  *dec_exp = pos + scale10;
  /* Strip trailing zeros (they carry no information; rounding code
   * treats missing digits as zero).  dec_exp must be computed from
   * the unstripped length. */
  while (pos > 1 && digits[pos - 1] == '0')
    pos--;
  return pos;
}

/* Round the digit string to keep `keep` significant digits
 * (keep >= 1).  Updates count/dec_exp.  Digits beyond the exact
 * expansion are zero, so a tie is exactly "5 followed by nothing". */
static void round_digits(char *digits, int *count, int *dec_exp, int keep) {
  if (keep >= *count)
    return;
  int round_up = 0;
  char first_dropped = digits[keep];
  if (first_dropped > '5') {
    round_up = 1;
  } else if (first_dropped == '5') {
    int any_more = 0;
    for (int i = keep + 1; i < *count; i++)
      if (digits[i] != '0')
        any_more = 1;
    if (any_more || ((digits[keep - 1] - '0') & 1))
      round_up = 1;
  }
  *count = keep;
  if (!round_up)
    return;
  int i = keep - 1;
  while (i >= 0 && digits[i] == '9')
    digits[i--] = '0';
  if (i < 0) {
    digits[0] = '1';
    *count = 1;
    (*dec_exp)++;
  } else {
    digits[i]++;
  }
  while (*count > 1 && digits[*count - 1] == '0')
    (*count)--;
}

struct float_spec {
  int width, left, zero, plus, space, alt, precision, upper;
};

/* Emit sign + body with width padding.  Body is built in buf. */
static void emit_float(struct sink *s, const char *body, int negative,
                       const struct float_spec *sp, int zero_pad_ok) {
  const char *sign = negative ? "-" : sp->plus ? "+" : sp->space ? " " : "";
  int body_len = (int)strlen(body);
  int total = body_len + (int)strlen(sign);
  int pad = sp->width > total ? sp->width - total : 0;
  if (!sp->left && !(sp->zero && zero_pad_ok))
    sink_pad(s, ' ', pad);
  sink_write(s, sign, strlen(sign));
  if (!sp->left && sp->zero && zero_pad_ok)
    sink_pad(s, '0', pad);
  sink_write(s, body, (size_t)body_len);
  if (sp->left)
    sink_pad(s, ' ', pad);
}

static void format_float(struct sink *s, double x, char conv,
                         const struct float_spec *sp) {
  int negative = signbit(x) != 0;
  char body[1200];
  if (isnan(x) || isinf(x)) {
    const char *word = isnan(x) ? (sp->upper ? "NAN" : "nan")
                                : (sp->upper ? "INF" : "inf");
    emit_float(s, word, negative, sp, 0);
    return;
  }
  if (conv == 'a' || conv == 'A') {
    /* Hexadecimal float, exact from the bit pattern. */
    uint64_t bits;
    memcpy(&bits, &x, sizeof bits);
    int exp_field = (int)((bits >> 52) & 0x7FF);
    uint64_t frac = bits & ((1ULL << 52) - 1);
    int precision = sp->precision;
    char hexdigits[14];
    int nd = 0;
    hexdigits[nd++] = exp_field == 0 ? '0' : '1';
    for (int i = 12; i >= 0; i--)
      hexdigits[nd++] = "0123456789abcdef"[(frac >> (i * 4)) & 0xF];
    int keep = precision < 0 ? 14 : precision + 1;
    if (keep < 14) {
      /* Round half even on dropped hex digits. */
      int round_up = 0;
      int first = hexdigits[keep] <= '9' ? hexdigits[keep] - '0'
                                          : hexdigits[keep] - 'a' + 10;
      if (first > 8) {
        round_up = 1;
      } else if (first == 8) {
        int any = 0;
        for (int i = keep + 1; i < 14; i++)
          if (hexdigits[i] != '0')
            any = 1;
        int last = hexdigits[keep - 1] <= '9'
                       ? hexdigits[keep - 1] - '0'
                       : hexdigits[keep - 1] - 'a' + 10;
        if (any || (last & 1))
          round_up = 1;
      }
      nd = keep;
      if (round_up) {
        int i = nd - 1;
        while (i >= 0 && hexdigits[i] == 'f')
          hexdigits[i--] = '0';
        if (i < 0) {
          hexdigits[0] = '1';
          nd = 1;
          exp_field++;
        } else {
          hexdigits[i] = hexdigits[i] == '9' ? 'a' : (char)(hexdigits[i] + 1);
        }
      }
    }
    if (precision < 0)
      while (nd > 1 && hexdigits[nd - 1] == '0')
        nd--;
    int p_exp = exp_field == 0 ? -1022 : exp_field - 1023;
    if (x == 0)
      p_exp = 0;
    char *p = body;
    *p++ = '0';
    *p++ = sp->upper ? 'X' : 'x';
    *p++ = hexdigits[0];
    if (nd > 1 || sp->alt || precision > 0) {
      *p++ = '.';
      for (int i = 1; i < nd; i++)
        *p++ = sp->upper && hexdigits[i] >= 'a'
                   ? (char)(hexdigits[i] - 'a' + 'A')
                   : hexdigits[i];
      for (int i = nd - 1; i < precision; i++)
        *p++ = '0';
    }
    *p++ = sp->upper ? 'P' : 'p';
    if (p_exp < 0) {
      *p++ = '-';
      p_exp = -p_exp;
    } else {
      *p++ = '+';
    }
    char rev[8];
    int ri = 0;
    if (p_exp == 0)
      rev[ri++] = '0';
    while (p_exp) {
      rev[ri++] = (char)('0' + p_exp % 10);
      p_exp /= 10;
    }
    while (ri)
      *p++ = rev[--ri];
    *p = 0;
    emit_float(s, body, negative, sp, 1);
    return;
  }

  char digits[800];
  int dec_exp = 1, count;
  if (x == 0) {
    digits[0] = '0';
    count = 1;
    dec_exp = 1;
  } else {
    count = double_decimal_digits(x, digits, &dec_exp);
  }
  int precision = sp->precision < 0 ? 6 : sp->precision;

  if (conv == 'e' || conv == 'E') {
    round_digits(digits, &count, &dec_exp, precision + 1);
    char *p = body;
    *p++ = digits[0];
    if (precision > 0 || sp->alt) {
      *p++ = '.';
      for (int i = 1; i <= precision; i++)
        *p++ = i < count ? digits[i] : '0';
    }
    *p++ = sp->upper ? 'E' : 'e';
    int e = dec_exp - 1;
    *p++ = e < 0 ? '-' : '+';
    if (e < 0)
      e = -e;
    if (e < 10)
      *p++ = '0';
    char rev[8];
    int ri = 0;
    if (e == 0)
      rev[ri++] = '0';
    while (e) {
      rev[ri++] = (char)('0' + e % 10);
      e /= 10;
    }
    while (ri)
      *p++ = rev[--ri];
    *p = 0;
  } else if (conv == 'f' || conv == 'F') {
    /* Keep digits down to the 10^-precision place. */
    int keep = dec_exp + precision;
    if (keep < 1) {
      /* The last kept place is above the most significant digit:
       * rounds to zero, except keep == 0 with value >= half of the
       * last place (first digit > 5, or 5 with more after; an exact
       * tie rounds to even zero). */
      int up = 0;
      if (keep == 0 && x != 0) {
        if (digits[0] > '5')
          up = 1;
        else if (digits[0] == '5')
          for (int i = 1; i < count; i++)
            if (digits[i] != '0')
              up = 1;
      }
      digits[0] = up ? '1' : '0';
      count = 1;
      dec_exp = up ? 1 - precision : 1;
    } else {
      round_digits(digits, &count, &dec_exp, keep);
    }
    char *p = body;
    if (dec_exp <= 0) {
      *p++ = '0';
    } else {
      for (int i = 0; i < dec_exp; i++)
        *p++ = i < count ? digits[i] : '0';
    }
    if (precision > 0 || sp->alt) {
      *p++ = '.';
      for (int i = 0; i < precision; i++) {
        int idx = dec_exp + i;
        *p++ = (idx >= 0 && idx < count) ? digits[idx] : '0';
      }
    }
    *p = 0;
  } else { /* %g / %G */
    int sig = precision == 0 ? 1 : precision;
    round_digits(digits, &count, &dec_exp, sig);
    int e = dec_exp - 1;
    if (e < -4 || e >= sig) {
      /* %e style with sig-1 fraction digits. */
      struct float_spec sub = *sp;
      sub.precision = sig - 1;
      /* Rebuild via the %e path on the rounded value is wrong;
       * format directly from digits. */
      char *p = body;
      *p++ = digits[0];
      int frac_digits = sig - 1;
      if (!sp->alt)
        while (frac_digits > 0 &&
               (frac_digits >= count || digits[frac_digits] == '0'))
          frac_digits--;
      if (frac_digits > 0 || sp->alt) {
        *p++ = '.';
        for (int i = 1; i <= frac_digits; i++)
          *p++ = i < count ? digits[i] : '0';
      }
      *p++ = sp->upper ? 'E' : 'e';
      *p++ = e < 0 ? '-' : '+';
      int ae = e < 0 ? -e : e;
      if (ae < 10)
        *p++ = '0';
      char rev[8];
      int ri = 0;
      if (ae == 0)
        rev[ri++] = '0';
      while (ae) {
        rev[ri++] = (char)('0' + ae % 10);
        ae /= 10;
      }
      while (ri)
        *p++ = rev[--ri];
      *p = 0;
      (void)sub;
    } else {
      /* %f style with sig-1-e fraction digits. */
      int frac = sig - 1 - e;
      char *p = body;
      if (dec_exp <= 0) {
        *p++ = '0';
      } else {
        for (int i = 0; i < dec_exp; i++)
          *p++ = i < count ? digits[i] : '0';
      }
      int frac_digits = frac;
      if (!sp->alt)
        while (frac_digits > 0) {
          int idx = dec_exp + frac_digits - 1;
          char d = (idx >= 0 && idx < count) ? digits[idx] : '0';
          if (d != '0')
            break;
          frac_digits--;
        }
      if (frac_digits > 0 || sp->alt) {
        *p++ = '.';
        for (int i = 0; i < frac_digits; i++) {
          int idx = dec_exp + i;
          *p++ = (idx >= 0 && idx < count) ? digits[idx] : '0';
        }
      }
      *p = 0;
    }
  }
  emit_float(s, body, negative, sp, 1);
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
    } else if (*p == 'L') {
      length = 4; /* long double == double on this target */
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
      if (length == 1) { /* %lc */
        wchar_t wc = (wchar_t)va_arg(ap, int);
        char tmp[8];
        mbstate_t ps = {0, 0};
        size_t n = wcrtomb(tmp, wc, &ps);
        if (n == (size_t)-1)
          n = 0;
        int pad = width > (int)n ? width - (int)n : 0;
        if (!left)
          sink_pad(s, ' ', pad);
        sink_write(s, tmp, n);
        if (left)
          sink_pad(s, ' ', pad);
        break;
      }
      char ch = (char)va_arg(ap, int);
      if (!left)
        sink_pad(s, ' ', width - 1);
      sink_putc(s, ch);
      if (left)
        sink_pad(s, ' ', width - 1);
      break;
    }
    case 's': {
      if (length == 1) { /* %ls */
        const wchar_t *wstr = va_arg(ap, const wchar_t *);
        if (wstr == NULL)
          wstr = L"(null)";
        size_t wlen = wcslen(wstr);
        if (precision >= 0 && wlen > (size_t)precision)
          wlen = (size_t)precision;
        char *tmp = malloc(wlen * 4 + 1);
        size_t n = 0;
        if (tmp) {
          mbstate_t ps = {0, 0};
          const wchar_t *src = wstr;
          n = wcsnrtombs(tmp, &src, wlen, wlen * 4, &ps);
          if (n == (size_t)-1)
            n = 0;
          tmp[n] = 0;
        }
        int pad = width > (int)n ? width - (int)n : 0;
        if (!left)
          sink_pad(s, ' ', pad);
        if (tmp)
          sink_write(s, tmp, n);
        if (left)
          sink_pad(s, ' ', pad);
        free(tmp);
        break;
      }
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
    case 'f':
    case 'F':
    case 'e':
    case 'E':
    case 'g':
    case 'G':
    case 'a':
    case 'A': {
      double v = va_arg(ap, double);
      struct float_spec sp = {width, left, zero, plus, space, alt,
                              precision, conv >= 'A' && conv <= 'Z'};
      format_float(s, v, conv, &sp);
      break;
    }
    case 'n': {
      int *out = va_arg(ap, int *);
      if (out)
        *out = (int)(s->len - start_len);
      break;
    }
    default:
      /* Unsupported: emit literally, consume nothing.  Deliberately
       * visible instead of silently wrong. */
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

/* --- Phase 3a stdio completion --- */

int ungetc(int c, FILE *stream) {
  if (c == EOF || stream->pushback_plus1 != 0)
    return EOF;
  stream->pushback_plus1 = (unsigned char)c + 1;
  stream->eof = 0;
  return (unsigned char)c;
}

void rewind(FILE *stream) {
  fseek(stream, 0, SEEK_SET);
  clearerr(stream);
}

int fgetpos(FILE *restrict stream, fpos_t *restrict pos) {
  long p = ftell(stream);
  if (p < 0)
    return -1;
  *pos = p;
  return 0;
}
int fsetpos(FILE *stream, const fpos_t *pos) {
  return fseek(stream, (long)*pos, SEEK_SET);
}

FILE *freopen(const char *restrict path, const char *restrict mode,
              FILE *restrict stream) {
  if (path == NULL) {
    /* Mode change only: accept, nothing to do. */
    (void)mode;
    return stream;
  }
  fflush(stream);
  if (stream->fd > 2)
    close(stream->fd);
  FILE *fresh = fopen(path, mode);
  if (fresh == NULL) {
    stream->fd = -1;
    return NULL;
  }
  int fd = fresh->fd;
  /* Detach fresh from the registry and free the shell. */
  for (int i = 0; i < MAX_OPEN_FILES; ++i)
    if (open_files[i] == fresh)
      open_files[i] = NULL;
  free(fresh);
  stream->fd = fd;
  stream->eof = 0;
  stream->error = 0;
  stream->buf_len = 0;
  stream->pushback_plus1 = 0;
  return stream;
}

void setbuf(FILE *restrict stream, char *restrict buf) {
  setvbuf(stream, buf, buf ? _IOFBF : _IONBF, BUFSIZ);
}
int setvbuf(FILE *restrict stream, char *restrict buf, int mode,
            size_t size) {
  (void)buf;
  (void)size;
  if (mode != _IOFBF && mode != _IOLBF && mode != _IONBF) {
    errno = EINVAL;
    return -1;
  }
  fflush(stream);
  stream->unbuffered = mode == _IONBF;
  return 0;
}

char *tmpnam(char *s) {
  static char buf[L_tmpnam];
  static unsigned counter;
  char *out = s ? s : buf;
  /* \Storage Card is the writable volume on the target. */
  snprintf(out, L_tmpnam, "\\Storage Card\\tmp%u.tmp", counter++);
  return out;
}

FILE *tmpfile(void) {
  char name[L_tmpnam];
  tmpnam(name);
  FILE *f = fopen(name, "w+b");
  if (f)
    unlink(name); /* fd stays valid; name gone */
  return f;
}

/* --- wide stdio over the narrow layer --- */

int fwide(FILE *stream, int mode) {
  (void)stream;
  return mode; /* orientation is not locked; see wchar.h */
}

static struct {
  int fd;
  wchar_t pending;
} fgetwc_slots[8];

wint_t fgetwc(FILE *stream) {
  for (int i = 0; i < 8; i++) {
    if (fgetwc_slots[i].pending != 0 && fgetwc_slots[i].fd == stream->fd) {
      wchar_t wc = fgetwc_slots[i].pending;
      fgetwc_slots[i].pending = 0;
      return wc;
    }
  }
  /* Read one UTF-8 sequence byte by byte through fgetc/ungetc. */
  char bytes[4];
  int c = fgetc(stream);
  if (c == EOF)
    return WEOF;
  bytes[0] = (char)c;
  mbstate_t ps = {0, 0};
  wchar_t wc;
  size_t used = mbrtowc(&wc, bytes, 1, &ps);
  int n = 1;
  while (used == (size_t)-2 && n < 4) {
    c = fgetc(stream);
    if (c == EOF)
      break;
    bytes[n++] = (char)c;
    used = mbrtowc(&wc, bytes, (size_t)n, &ps);
  }
  if (used == (size_t)-1 || used == (size_t)-2) {
    stream->error = 1;
    errno = EILSEQ;
    return WEOF;
  }
  if (ps.__state == 1) {
    /* Supplementary character: first unit now, second via a
     * one-unit pending slot in the pushback... pushback holds one
     * byte only, so stash the low surrogate in a static per-stream
     * table keyed by fd. */
    for (int i = 0; i < 8; i++) {
      if (fgetwc_slots[i].pending == 0) {
        fgetwc_slots[i].fd = stream->fd;
        fgetwc_slots[i].pending = ps.__wc;
        break;
      }
    }
    return wc;
  }
  return wc;
}
wint_t getwc(FILE *stream) { return fgetwc(stream); }
wint_t getwchar(void) { return fgetwc(stdin); }

wchar_t *fgetws(wchar_t *restrict s, int n, FILE *restrict stream) {
  if (n <= 0)
    return NULL;
  int i = 0;
  while (i < n - 1) {
    wint_t c = fgetwc(stream);
    if (c == WEOF)
      break;
    s[i++] = (wchar_t)c;
    if (c == L'\n')
      break;
  }
  if (i == 0)
    return NULL;
  s[i] = 0;
  return s;
}

wint_t fputwc(wchar_t c, FILE *stream) {
  /* Surrogate pairs: buffer a high surrogate until the low arrives. */
  static struct {
    int fd;
    wchar_t high;
  } slots[8];
  mbstate_t ps = {0, 0};
  for (int i = 0; i < 8; i++) {
    if (slots[i].high != 0 && slots[i].fd == stream->fd) {
      ps.__state = 2;
      ps.__wc = slots[i].high;
      slots[i].high = 0;
      break;
    }
  }
  char tmp[4];
  size_t n = wcrtomb(tmp, c, &ps);
  if (n == (size_t)-1) {
    stream->error = 1;
    return WEOF;
  }
  if (ps.__state == 2) {
    for (int i = 0; i < 8; i++) {
      if (slots[i].high == 0) {
        slots[i].fd = stream->fd;
        slots[i].high = ps.__wc;
        break;
      }
    }
    return c;
  }
  return fwrite(tmp, 1, n, stream) == n ? c : WEOF;
}
wint_t putwc(wchar_t c, FILE *stream) { return fputwc(c, stream); }
wint_t putwchar(wchar_t c) { return fputwc(c, stdout); }

int fputws(const wchar_t *restrict s, FILE *restrict stream) {
  for (; *s; s++)
    if (fputwc(*s, stream) == WEOF)
      return EOF;
  return 0;
}

wint_t ungetwc(wint_t c, FILE *stream) {
  if (c == WEOF || c > 0x7F)
    return WEOF; /* one-byte pushback: ASCII only, documented */
  return ungetc((int)c, stream) == EOF ? WEOF : c;
}

int vswprintf(wchar_t *restrict s, size_t n,
              const wchar_t *restrict format, va_list ap) {
  /* Convert the format to UTF-8 and run the narrow formatter.
   * %ls/%lc in the wide format keep their meaning because the
   * narrow formatter handles them; %s/%c in a wide format mean
   * wide in C99, so rewrite bare %s->%ls and %c->%lc. */
  size_t flen = wcslen(format);
  char *fmt = malloc(flen * 4 + 1);
  if (!fmt)
    return -1;
  mbstate_t ps = {0, 0};
  const wchar_t *src = format;
  size_t fmt_bytes = wcsrtombs(fmt, &src, flen * 4 + 1, &ps);
  if (fmt_bytes == (size_t)-1) {
    free(fmt);
    return -1;
  }
  fmt[fmt_bytes] = 0;
  char *rewritten = malloc(fmt_bytes * 2 + 1);
  if (!rewritten) {
    free(fmt);
    return -1;
  }
  size_t ri = 0;
  for (size_t i = 0; i < fmt_bytes; i++) {
    rewritten[ri++] = fmt[i];
    if (fmt[i] == '%' && i + 1 < fmt_bytes) {
      /* Copy flags/width/precision, then check conversion. */
      size_t j = i + 1;
      if (fmt[j] == '%') {
        rewritten[ri++] = fmt[j];
        i = j;
        continue;
      }
      while (j < fmt_bytes && strchr("-+ #0", fmt[j]))
        j++;
      while (j < fmt_bytes && ((fmt[j] >= '0' && fmt[j] <= '9') ||
                               fmt[j] == '*' || fmt[j] == '.'))
        j++;
      int has_l = 0;
      size_t k = j;
      while (k < fmt_bytes && strchr("hlLzjt", fmt[k])) {
        if (fmt[k] == 'l')
          has_l = 1;
        k++;
      }
      if (k < fmt_bytes && (fmt[k] == 's' || fmt[k] == 'c') && !has_l) {
        for (size_t t = i + 1; t < k; t++)
          rewritten[ri++] = fmt[t];
        rewritten[ri++] = 'l';
        rewritten[ri++] = fmt[k];
        i = k;
      }
    }
  }
  rewritten[ri] = 0;
  free(fmt);
  /* Format to a growable UTF-8 buffer, then convert out. */
  size_t cap = 256;
  char *out = malloc(cap);
  int len = -1;
  while (out) {
    va_list aq;
    va_copy(aq, ap);
    len = vsnprintf(out, cap, rewritten, aq);
    va_end(aq);
    if (len < 0 || (size_t)len < cap)
      break;
    cap = (size_t)len + 1;
    char *bigger = realloc(out, cap);
    if (!bigger) {
      free(out);
      out = NULL;
      break;
    }
    out = bigger;
  }
  free(rewritten);
  if (!out || len < 0) {
    free(out);
    return -1;
  }
  mbstate_t ps2 = {0, 0};
  const char *p = out;
  size_t units = mbsrtowcs(s, &p, n > 0 ? n - 1 : 0, &ps2);
  if (units == (size_t)-1) {
    free(out);
    return -1;
  }
  if (n > 0)
    s[units] = 0;
  /* Return value: units that would have been written. */
  mbstate_t ps3 = {0, 0};
  const char *p2 = out;
  size_t total = mbsrtowcs(NULL, &p2, 0, &ps3);
  free(out);
  if (total >= n && n > 0)
    return -1; /* C99: negative on truncation */
  return (int)total;
}

int swprintf(wchar_t *restrict s, size_t n, const wchar_t *restrict format,
             ...) {
  va_list ap;
  va_start(ap, format);
  int rc = vswprintf(s, n, format, ap);
  va_end(ap);
  return rc;
}

int vfwprintf(FILE *restrict stream, const wchar_t *restrict format,
              va_list ap) {
  size_t cap = 256;
  wchar_t *buf = malloc(cap * sizeof(wchar_t));
  int len = -1;
  while (buf) {
    va_list aq;
    va_copy(aq, ap);
    len = vswprintf(buf, cap, format, aq);
    va_end(aq);
    if (len >= 0)
      break;
    cap *= 4;
    if (cap > 1 << 20) {
      free(buf);
      return -1;
    }
    wchar_t *bigger = realloc(buf, cap * sizeof(wchar_t));
    if (!bigger) {
      free(buf);
      return -1;
    }
    buf = bigger;
  }
  if (!buf)
    return -1;
  int rc = fputws(buf, stream) == EOF ? -1 : len;
  free(buf);
  return rc;
}

int fwprintf(FILE *restrict stream, const wchar_t *restrict format, ...) {
  va_list ap;
  va_start(ap, format);
  int rc = vfwprintf(stream, format, ap);
  va_end(ap);
  return rc;
}
int vwprintf(const wchar_t *restrict format, va_list ap) {
  return vfwprintf(stdout, format, ap);
}
int wprintf(const wchar_t *restrict format, ...) {
  va_list ap;
  va_start(ap, format);
  int rc = vfwprintf(stdout, format, ap);
  va_end(ap);
  return rc;
}

int vasprintf(char **restrict strp, const char *restrict format, va_list ap) {
  size_t cap = 256;
  char *buf = malloc(cap);
  while (buf) {
    va_list aq;
    va_copy(aq, ap);
    int len = vsnprintf(buf, cap, format, aq);
    va_end(aq);
    if (len < 0) {
      free(buf);
      return -1;
    }
    if ((size_t)len < cap) {
      *strp = buf;
      return len;
    }
    cap = (size_t)len + 1;
    char *bigger = realloc(buf, cap);
    if (!bigger) {
      free(buf);
      return -1;
    }
    buf = bigger;
  }
  return -1;
}
int asprintf(char **restrict strp, const char *restrict format, ...) {
  va_list ap;
  va_start(ap, format);
  int rc = vasprintf(strp, format, ap);
  va_end(ap);
  return rc;
}

/* --- popen / unlocked stdio (see <stdio.h> for the contract) --- */

FILE *popen(const char *command, const char *mode) {
  (void)command;
  (void)mode;
  errno = ENOSYS; /* no shell, no child processes */
  return NULL;
}
int pclose(FILE *stream) {
  (void)stream;
  errno = EINVAL; /* never a popen stream */
  return -1;
}
int getc_unlocked(FILE *stream) { return fgetc(stream); }
int putc_unlocked(int c, FILE *stream) { return fputc(c, stream); }
int getchar_unlocked(void) { return fgetc(stdin); }
int putchar_unlocked(int c) { return fputc(c, stdout); }
void flockfile(FILE *stream) { (void)stream; }
int ftrylockfile(FILE *stream) {
  (void)stream;
  return 0;
}
void funlockfile(FILE *stream) { (void)stream; }

/* --- MSVC CRT names (design/msvc.md) --- */

/* _snprintf/_vsnprintf keep MSVC semantics, which differ from
 * C99 snprintf: if the output does not fit (including the NUL),
 * the buffer holds the first count bytes with NO terminating
 * NUL and the return value is -1.  Code written against MSVC
 * relies on exactly this. */
int _vsnprintf(char *restrict str, size_t count,
               const char *restrict format, va_list ap) {
  if (count == 0)
    return -1;
  va_list aq;
  va_copy(aq, ap);
  int rc = vsnprintf(str, count, format, ap);
  if (rc < 0 || (size_t)rc >= count) {
    /* vsnprintf NUL-terminated at count-1; MSVC would have
     * stored count characters.  Re-run into a scratch buffer
     * only when needed to recover that last byte. */
    if (rc >= 0) {
      size_t need = (size_t)rc + 1;
      char *tmp = (char *)malloc(need);
      if (tmp != NULL) {
        vsnprintf(tmp, need, format, aq);
        memcpy(str, tmp, count);
        free(tmp);
      }
    }
    va_end(aq);
    return -1;
  }
  va_end(aq);
  return rc;
}

int _snprintf(char *restrict str, size_t count,
              const char *restrict format, ...) {
  va_list ap;
  va_start(ap, format);
  int rc = _vsnprintf(str, count, format, ap);
  va_end(ap);
  return rc;
}

int _fileno(FILE *stream) { return fileno(stream); }
