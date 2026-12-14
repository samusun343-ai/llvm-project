/*===-- io.h - WinCE minimal libc (MSVC-compat surface) -----------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Portable code that sees _WIN32 commonly includes <io.h> and calls
 * the underscore-prefixed CRT names.  They are thin wrappers over the
 * POSIX fd layer (src/file.c); flags use the same values as
 * <fcntl.h> in this libc, so _O_* are aliases, not translations.
 * Everything is binary: _setmode() accepts _O_BINARY/_O_TEXT and
 * reports _O_BINARY.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_IO_H
#define _WINCE_LIBCMIN_IO_H

#include <fcntl.h>
#include <stddef.h>
#include <sys/types.h>
#include <unistd.h>
#include <wchar.h> /* wchar_t for _wopen */ /* F_OK/R_OK/W_OK/X_OK, read/write/close decls */
#if defined(__has_include)
# if __has_include(<wince/msvc_compat.h>)
/* MSVC CRT names that generated LLVM libc headers do not declare
 * (design/libc-migration.md section 9).  Absent in the bare
 * libc-min include tree, where the names are declared by
 * libc-min's own string.h/stdlib.h/... instead. */
#  include <wince/msvc_compat.h>
# endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define _O_RDONLY O_RDONLY
#define _O_WRONLY O_WRONLY
#define _O_RDWR O_RDWR
#define _O_CREAT O_CREAT
#define _O_EXCL O_EXCL
#define _O_TRUNC O_TRUNC
#define _O_APPEND O_APPEND
#define _O_BINARY O_BINARY
#define _O_TEXT O_TEXT
#define _O_NOINHERIT O_CLOEXEC

int _open(const char *path, int flags, ...);
int _wopen(const wchar_t *path, int flags, ...);
int _close(int fd);
int _read(int fd, void *buf, unsigned int count);
int _write(int fd, const void *buf, unsigned int count);
long _lseek(int fd, long offset, int whence);
long long _lseeki64(int fd, long long offset, int whence);
int _access(const char *path, int mode);
int _isatty(int fd);
int _unlink(const char *path);
int _setmode(int fd, int mode);

long _filelength(int fd);
long long _filelengthi64(int fd);
long _tell(int fd);
long long _telli64(int fd);
int _eof(int fd);
int _chsize(int fd, long size);
int _dup(int fd);
int _dup2(int oldfd, int newfd);
int _pipe(int pipefd[2], unsigned int psize, int mode);

#ifdef __cplusplus
}
#endif
#endif
