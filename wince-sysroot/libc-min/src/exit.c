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

/* POSIX spelling of _Exit (unistd.h). */
__attribute__((noreturn)) void _exit(int status) {
  __wince_exit_process(status);
}

/* pause(): wait for a signal.  No signal is ever delivered
 * asynchronously here (signal.h), so this sleeps until the process
 * is terminated from outside; it never returns EINTR.  Programs
 * that install a handler and pause() expecting delivery will hang
 * rather than spin -- the honest failure mode for this platform. */
int pause(void) {
  for (;;)
    Sleep(0xFFFFFFFFu);
}

__attribute__((noreturn)) void abort(void) {
  /* No SIGABRT delivery on WinCE; flush stdio so diagnostics survive,
   * then terminate with a distinctive code. */
  __wince_stdio_fini();
  RaiseException(0xE0000002u, 0, 0, NULL);
  __wince_exit_process(134); /* 128 + SIGABRT, by convention */
}

/* --- signal.h: synchronous raise only (see the header) --- */

#include <errno.h>
#include <signal.h>

#define WINCE_NSIG 32
static __wince_sighandler_t wince_signal_handlers[WINCE_NSIG];
static int wince_signal_flags[WINCE_NSIG];

__wince_sighandler_t signal(int sig, __wince_sighandler_t handler) {
  if (sig <= 0 || sig >= WINCE_NSIG || sig == SIGKILL || sig == SIGSTOP) {
    errno = EINVAL;
    return SIG_ERR;
  }
  __wince_sighandler_t previous = wince_signal_handlers[sig];
  wince_signal_handlers[sig] = handler;
  wince_signal_flags[sig] = 0;
  return previous;
}

int raise(int sig) {
  if (sig <= 0 || sig >= WINCE_NSIG) {
    errno = EINVAL;
    return -1;
  }
  __wince_sighandler_t handler = wince_signal_handlers[sig];
  if (handler == SIG_IGN)
    return 0;
  if (handler != SIG_DFL) {
    /* Keep the handler installed (BSD semantics), which is what
     * interpreter SIGINT hooks want, unless SA_RESETHAND was set. */
    if (wince_signal_flags[sig] & SA_RESETHAND) {
      wince_signal_handlers[sig] = SIG_DFL;
      wince_signal_flags[sig] = 0;
    }
    handler(sig);
    return 0;
  }
  switch (sig) {
  case SIGCHLD:
  case SIGURG:
  case SIGWINCH:
  case SIGCONT:
    return 0; /* default action is to ignore */
  case SIGABRT:
    abort();
  default:
    __wince_stdio_fini();
    RaiseException(0xE0000000u + (DWORD)sig, 0, 0, NULL);
    __wince_exit_process(128 + sig);
  }
}

int sigemptyset(sigset_t *set) {
  if (set == NULL) { errno = EINVAL; return -1; }
  for (int i = 0; i < 4; ++i) set->__bits[i] = 0;
  return 0;
}
int sigfillset(sigset_t *set) {
  if (set == NULL) { errno = EINVAL; return -1; }
  for (int i = 0; i < 4; ++i) set->__bits[i] = ~0ul;
  return 0;
}
static int sigset_bit(sigset_t *set, int sig, int on) {
  if (set == NULL || sig <= 0 || sig >= WINCE_NSIG) {
    errno = EINVAL;
    return -1;
  }
  if (on)
    set->__bits[sig / 32] |= 1ul << (sig % 32);
  else
    set->__bits[sig / 32] &= ~(1ul << (sig % 32));
  return 0;
}
int sigaddset(sigset_t *set, int sig) { return sigset_bit(set, sig, 1); }
int sigdelset(sigset_t *set, int sig) { return sigset_bit(set, sig, 0); }
int sigismember(const sigset_t *set, int sig) {
  if (set == NULL || sig <= 0 || sig >= WINCE_NSIG) {
    errno = EINVAL;
    return -1;
  }
  return (set->__bits[sig / 32] >> (sig % 32)) & 1ul;
}
int sigaction(int sig, const struct sigaction *act,
              struct sigaction *oldact) {
  if (sig <= 0 || sig >= WINCE_NSIG || sig == SIGKILL || sig == SIGSTOP) {
    errno = EINVAL;
    return -1;
  }
  if (oldact != NULL) {
    oldact->sa_handler = wince_signal_handlers[sig];
    sigemptyset(&oldact->sa_mask);
    oldact->sa_flags = wince_signal_flags[sig];
  }
  if (act != NULL) {
    wince_signal_handlers[sig] = act->sa_handler;
    wince_signal_flags[sig] = act->sa_flags;
  }
  return 0;
}

/* --- setjmp.h: callee-saved registers + sp + lr (see the header) --- */

#include <setjmp.h>

#if defined(__arm__)
/* Written with low registers only so the same text assembles in
 * ARM and Thumb-1 mode.  jmp_buf layout: r4-r11 at offsets 0..28,
 * sp at 32, lr at 36. */
__attribute__((naked, returns_twice)) int setjmp(jmp_buf env) {
  __asm__ volatile(
      "str r4, [r0, #0]\n"
      "str r5, [r0, #4]\n"
      "str r6, [r0, #8]\n"
      "str r7, [r0, #12]\n"
      "mov r1, r8\n"
      "str r1, [r0, #16]\n"
      "mov r1, r9\n"
      "str r1, [r0, #20]\n"
      "mov r1, r10\n"
      "str r1, [r0, #24]\n"
      "mov r1, r11\n"
      "str r1, [r0, #28]\n"
      "mov r1, sp\n"
      "str r1, [r0, #32]\n"
      "mov r1, lr\n"
      "str r1, [r0, #36]\n"
      "movs r0, #0\n"
      "bx lr\n");
}

__attribute__((naked, noreturn)) void longjmp(jmp_buf env, int val) {
  __asm__ volatile(
      "ldr r4, [r0, #0]\n"
      "ldr r5, [r0, #4]\n"
      "ldr r6, [r0, #8]\n"
      "ldr r7, [r0, #12]\n"
      "ldr r2, [r0, #16]\n"
      "mov r8, r2\n"
      "ldr r2, [r0, #20]\n"
      "mov r9, r2\n"
      "ldr r2, [r0, #24]\n"
      "mov r10, r2\n"
      "ldr r2, [r0, #28]\n"
      "mov r11, r2\n"
      "ldr r2, [r0, #32]\n"
      "mov sp, r2\n"
      "ldr r2, [r0, #36]\n"
      "mov lr, r2\n"
      "cmp r1, #0\n"
      "bne 1f\n"
      "movs r1, #1\n"
      "1:\n"
      "movs r0, r1\n"
      "bx lr\n");
}
#else
/* Host builds (logic tests) never execute these; the target is ARM. */
__attribute__((returns_twice)) int setjmp(jmp_buf env) {
  (void)env;
  return 0;
}
__attribute__((noreturn)) void longjmp(jmp_buf env, int val) {
  (void)env;
  (void)val;
  abort();
}
#endif

/* Tail branches, not C wrappers: a wrapper frame between the
 * caller and setjmp/longjmp wedges on the second return
 * (measured on device, probe40; same fix in LLVM libc). */
#if defined(__arm__) || defined(__thumb__)
__attribute__((naked, returns_twice)) int _setjmp(jmp_buf env) {
  __asm__ volatile("ldr r3, =setjmp\n" "bx r3\n");
}
__attribute__((naked, noreturn)) void _longjmp(jmp_buf env, int val) {
  __asm__ volatile("ldr r3, =longjmp\n" "bx r3\n");
}
#else
__attribute__((returns_twice)) int _setjmp(jmp_buf env) {
  return setjmp(env);
}
__attribute__((noreturn)) void _longjmp(jmp_buf env, int val) {
  longjmp(env, val);
}
#endif
__attribute__((returns_twice)) int sigsetjmp(sigjmp_buf env, int savesigs) {
  (void)savesigs; /* no asynchronous delivery, nothing to save */
  return setjmp(env);
}
__attribute__((noreturn)) void siglongjmp(sigjmp_buf env, int val) {
  longjmp(env, val);
}
