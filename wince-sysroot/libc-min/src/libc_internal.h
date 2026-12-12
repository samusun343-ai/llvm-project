/*===-- libc_internal.h - libc-min internal contract --------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Internal interfaces between libc-min translation units and the crt0
 * contract (crt/crt_internal.h). Everything here is OS-layer code that
 * LLVM libc's __support/OSUtil/wince + File backend will absorb in
 * Phase 1c; public entry points (malloc, open, printf, ...) are then
 * provided by LLVM libc and this directory is deleted.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_INTERNAL_H
#define _WINCE_LIBCMIN_INTERNAL_H

#include "../../crt/crt_internal.h"
#include "../../crt/utfconv.h"
#include "../../crt/wince_api.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

/* errno.c: translate a Win32 error code (GetLastError) to errno and
 * store it. Returns -1 for convenience in error paths. */
int __wince_set_errno_from_last_error(void);
int __wince_errno_from_win32(DWORD code);

/* atexit.c */
void __wince_run_atexit(void);

/* file.c: fd layer */
void __wince_fd_init(const char *module_path_utf8);
void __wince_fd_fini(void);
/* Redirect fd 0/1/2 to a file (UTF-8 path). mode: 0=read,1=write-trunc,
 * 2=write-append. Returns 0 on success. This is the QEMU result-file
 * mechanism and the future driver/runtime option for stdio. */
int __wince_stdio_set_file(int fd, const char *path_utf8, int mode);
/* Convert a UTF-8 POSIX-ish path to a malloc'd UTF-16 WinCE path:
 * relative paths join the emulated cwd, '/' becomes '\'. NULL on OOM
 * or overlong path (errno set). Caller frees. */
uint16_t *__wince_path_to_utf16(const char *path_utf8);
/* Phase 2c (src/posix.c): resolve a UTF-8 path against the emulated
 * cwd into a malloc'd absolute, normalised, '/'-separated path
 * ("." and ".." folded lexically, duplicate separators collapsed,
 * no trailing separator except the root "/").  NULL on error. */
char *__wince_resolve_path(const char *path_utf8);
/* Same, relative to a directory fd (AT_FDCWD means the cwd). */
char *__wince_resolve_at(int dirfd, const char *path_utf8);
/* Convert an already-resolved absolute '/'-path to malloc'd UTF-16
 * with '\' separators for the OS boundary. */
uint16_t *__wince_resolved_to_utf16(const char *resolved_utf8);
/* fd introspection for the POSIX layer.  Kind values: */
#define WINCE_FD_FREE 0
#define WINCE_FD_FILE 1
#define WINCE_FD_DEBUG_OUT 2
#define WINCE_FD_NULL_IN 3
#define WINCE_FD_DIR 4
#define WINCE_FD_SOCKET 5 /* Phase 2c socket layer (src/socket.c) */
int __wince_fd_kind(int fd);
HANDLE __wince_fd_handle(int fd);      /* NULL unless WINCE_FD_FILE */
const char *__wince_fd_path(int fd);   /* resolved path or NULL */
/* Socket fds: allocate an fd owning a ws2 SOCKET (caller closes the
 * socket itself when this returns -1), look one up, and track the
 * O_NONBLOCK state fcntl/socket() set. */
int __wince_fd_alloc_socket(WINCE_SOCKET sock, int nonblock);
int __wince_fd_socket(int fd, WINCE_SOCKET *sock_out); /* 0 / -1 EBADF */
int __wince_fd_nonblock(int fd);                       /* 0/1, -1 EBADF */
int __wince_fd_set_nonblock(int fd, int nonblock);     /* record only */
/* Allocate a directory fd owning a copy of a resolved path. */
int __wince_open_dir_fd(const char *resolved_utf8);
/* Validate + detach a directory fd (fdopendir): frees the slot and
 * hands the stored resolved path to the caller.  0 on success. */
int __wince_fd_detach_dir(int fd, char **path_out);
/* Verify every component of a path (as written, before lexical
 * folding) exists and that non-final components are directories.
 * Resolution itself is lexical, so without this chdir("nope/..")
 * would wrongly succeed; chdir and realpath call it.  0 on success. */
int __wince_validate_components(const char *path_utf8);
/* POSIX unlink / MoveFileW on already-resolved paths, emulating
 * unlink-of-open-file without FILE_SHARE_DELETE (CE CreateFileW
 * rejects that bit): rename-to-trash + delete on last close, and
 * sharing-violation backoff for FSD-busy rename destinations.
 * 0 on success, -1 with errno set.  See file.c header comment. */
int __wince_unlink_resolved(const char *resolved);
int __wince_move_file_resolved(const char *old_resolved,
                               const char *new_resolved);

/* locale.c: built-in locale data (C/POSIX, en_US, ja_JP; UTF-8).
 * One row per supported locale; a locale_t picks a row per category.
 * time.c (strftime) and locale.c (localeconv/nl_langinfo) read the
 * row for their category through __wince_locale_data_for: loc NULL
 * means the calling thread's locale (uselocale) or the global one
 * when no thread locale is set; LC_GLOBAL_LOCALE always means the
 * global locale (setlocale). */
#include <locale.h>
struct __wince_locale_data {
  const char *name; /* canonical: "C", "en_US.UTF-8", "ja_JP.UTF-8" */
  const char *decimal_point;
  const char *thousands_sep;
  const char *grouping;
  const char *int_curr_symbol;
  const char *currency_symbol;
  const char *mon_decimal_point;
  const char *mon_thousands_sep;
  const char *mon_grouping;
  const char *positive_sign;
  const char *negative_sign;
  char int_frac_digits, frac_digits;
  char p_cs_precedes, p_sep_by_space, n_cs_precedes, n_sep_by_space;
  char p_sign_posn, n_sign_posn;
  char int_p_cs_precedes, int_p_sep_by_space;
  char int_n_cs_precedes, int_n_sep_by_space;
  char int_p_sign_posn, int_n_sign_posn;
  const char *day[7];    /* Sunday first */
  const char *abday[7];
  const char *mon[12];
  const char *abmon[12];
  const char *am_str, *pm_str;
  const char *d_t_fmt, *d_fmt, *t_fmt, *t_fmt_ampm;
  const char *yesexpr, *noexpr, *crncystr;
};
const struct __wince_locale_data *__wince_locale_data_for(locale_t loc,
                                                          int category);

/* stdio.c */
void __wince_stdio_fini(void);

/* pthread.c: register the main thread's stack range with emutls so
 * thread_local/errno are separate from unregistered threads, and
 * pre-allocate the main thread's errno slot.  Called from
 * __wince_libc_init through a weak reference, so programs that never
 * use pthread do not pull pthread.o (and its coredll imports) in. */
void __wince_pthread_init_main(void);

#endif
