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

void __wince_libc_init(const char *module_path_utf8) {
  if (libc_initialised)
    return;
  libc_initialised = 1;
  /* Register the main thread with emutls before any static
   * initialiser can touch a thread_local (Phase 2b). */
  if (__wince_pthread_init_main != NULL)
    __wince_pthread_init_main();
  /* Pre-allocate this thread's errno emutls slot while malloc works;
   * see src/errno.c for the recursion this avoids.  This is the
   * first thread_local access of the process. */
  (void)*__errno_location();
  __wince_fd_init(module_path_utf8);
}

void __wince_libc_reset_after_fini(void) {
  /* DLL unload/reload only (crt0_dll.c).  The atexit registry has
   * been drained by fini and the fd table closed; clearing the
   * latches lets a later __wince_libc_init re-seed both. */
  libc_initialised = 0;
  libc_finalised = 0;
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
