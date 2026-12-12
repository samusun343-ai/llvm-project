/*===-- init.c - libc initialisation/finalisation for crt0 --------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Implements the crt/crt_internal.h contract. __wince_libc_fini is
 * idempotent: crt0 calls it on normal return, exit() calls it before
 * terminating, and whichever happens first wins.
 *
 *===----------------------------------------------------------------------===*/

#include "libc_internal.h"

static int libc_initialised;
static int libc_finalised;

/* Weak: only present when pthread.o was pulled into the link by a
 * real pthread reference.  A weak undefined reference does not
 * extract an archive member, so thread-free programs stay free of
 * the pthread layer and its coredll imports. */
extern void __wince_pthread_init_main(void) __attribute__((weak));

/* Weak: only present when socket.o was pulled in by a real socket
 * reference.  Runs WSACleanup after the fd table has closed every
 * socket; socket-free programs stay free of ws2.dll. */
extern void __wince_socket_fini(void) __attribute__((weak));

/* Startup progress marker (temporary diagnostic; see
 * crt/crt_internal.h).  Raw coredll file calls only: no malloc, no
 * errno, no fd table, so it is safe at every startup stage and
 * cannot itself recurse into the machinery being diagnosed.  The
 * first call truncates the file, later calls append.  Failure to
 * open (no storage card) is silently ignored. */
void __wince_startup_marker(const char *stage) {
  static const uint16_t path[] = {
      '\\', 'S', 't', 'o', 'r', 'a', 'g', 'e', ' ', 'C', 'a', 'r', 'd',
      '\\', 'R', 'E', 'S', 'U', 'L', 'T', '-', 'S', 'T', 'A', 'R', 'T',
      'U', 'P', '.', 'T', 'X', 'T', 0};
  static int started;
  HANDLE file = CreateFileW(path, WINCE_GENERIC_WRITE, 0, NULL,
                            started ? WINCE_OPEN_ALWAYS : WINCE_CREATE_ALWAYS,
                            WINCE_FILE_ATTRIBUTE_NORMAL, NULL);
  if (file == WINCE_INVALID_HANDLE_VALUE)
    return;
  started = 1;
  SetFilePointer(file, 0, NULL, WINCE_FILE_END);
  size_t len = 0;
  while (stage[len] != '\0')
    ++len;
  DWORD written = 0;
  WriteFile(file, stage, (DWORD)len, &written, NULL);
  WriteFile(file, "\n", 1, &written, NULL);
  CloseHandle(file);
}

void __wince_libc_init(const char *module_path_utf8) {
  if (libc_initialised)
    return;
  libc_initialised = 1;
  /* Register the main thread with emutls before any static
   * initialiser can touch a thread_local (Phase 2b). */
  __wince_startup_marker("S3 pthread-init-main begin");
  if (__wince_pthread_init_main != NULL)
    __wince_pthread_init_main();
  __wince_startup_marker("S4 pthread-init-main done");
  /* Pre-allocate this thread's errno emutls slot while malloc works;
   * see src/errno.c for the recursion this avoids.  This is the
   * first thread_local access of the process. */
  __wince_startup_marker("S5 errno-touch begin");
  (void)*__errno_location();
  __wince_startup_marker("S6 errno-touch done");
  __wince_fd_init(module_path_utf8);
  __wince_startup_marker("S7 fd-init done");
}

void __wince_libc_fini(void) {
  if (libc_finalised)
    return;
  libc_finalised = 1;
  __wince_run_atexit();
  __wince_stdio_fini();
  __wince_fd_fini();
  if (__wince_socket_fini != NULL)
    __wince_socket_fini();
}
