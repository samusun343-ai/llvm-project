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

/* stdio.c */
void __wince_stdio_fini(void);

/* pthread.c: register the main thread's stack range with emutls so
 * thread_local/errno are separate from unregistered threads, and
 * pre-allocate the main thread's errno slot.  Called from
 * __wince_libc_init through a weak reference, so programs that never
 * use pthread do not pull pthread.o (and its coredll imports) in. */
void __wince_pthread_init_main(void);

#endif
