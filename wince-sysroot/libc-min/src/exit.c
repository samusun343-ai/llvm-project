/*===-- exit.c - exit / _Exit / abort -----------------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * There is no ExitProcess export on this device (verified 2026-12-12
 * against the generated coredll.def and every other generated .def).
 * Normal return from main/WinMain hands the code back to the loader
 * via crt0, which is the primary termination path. exit() called from
 * inside the program cannot return, so __wince_exit_process tries, in
 * order:
 *
 *   1. TerminateProcess with a pseudo-handle. Desktop Win32 uses
 *      (HANDLE)-1 for the current process; whether WinCE accepts that
 *      (or a process-id-as-handle, the other historical CE convention)
 *      is UNMEASURED. GetCurrentProcess/GetCurrentProcessId do not
 *      exist here to ask.
 *   2. ExitThread(code). On the primary thread this is expected to end
 *      the process on WinCE, but that too is UNMEASURED, and from a
 *      worker thread it would only end that thread.
 *   3. RaiseException, then spin. Last resort so we never return.
 *
 * The first QEMU run must determine which step actually terminates the
 * process with the right exit code; then delete the dead steps. The
 * strategy is isolated in this one function for exactly that reason.
 *
 *===----------------------------------------------------------------------===*/

#include "libc_internal.h"

#include <stdlib.h>

__attribute__((noreturn)) void __wince_exit_process(int code) {
  TerminateProcess((HANDLE)(intptr_t)-1, (DWORD)code);
  ExitThread((DWORD)code);
  RaiseException(0xE0000001u, 0, 0, NULL);
  for (;;)
    Sleep(0xFFFFFFFFu);
}

__attribute__((noreturn)) void exit(int status) {
  __wince_libc_fini(); /* atexit chain + stdio flush, guarded once */
  __wince_exit_process(status);
}

__attribute__((noreturn)) void _Exit(int status) {
  __wince_exit_process(status);
}

__attribute__((noreturn)) void abort(void) {
  /* No SIGABRT delivery on WinCE; flush stdio so diagnostics survive,
   * then terminate with a distinctive code. */
  __wince_stdio_fini();
  RaiseException(0xE0000002u, 0, 0, NULL);
  __wince_exit_process(134); /* 128 + SIGABRT, by convention */
}
