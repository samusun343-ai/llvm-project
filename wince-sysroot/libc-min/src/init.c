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

void __wince_libc_init(const char *module_path_utf8) {
  if (libc_initialised)
    return;
  libc_initialised = 1;
  __wince_fd_init(module_path_utf8);
}

void __wince_libc_fini(void) {
  if (libc_finalised)
    return;
  libc_finalised = 1;
  __wince_run_atexit();
  __wince_stdio_fini();
  __wince_fd_fini();
}
