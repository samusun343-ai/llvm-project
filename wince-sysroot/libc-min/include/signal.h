/*===-- signal.h - WinCE minimal libc -----------------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * WinCE has no POSIX signal delivery (design.md: "raise/abort程度まで",
 * no signalisation of hardware exceptions).  This header provides the
 * C11 surface so portable code compiles and behaves sanely:
 * signal() records a handler, raise() invokes it synchronously in
 * the calling thread, and the default action for the fatal signals
 * terminates the process.  Nothing is ever delivered asynchronously,
 * so e.g. a SIGINT handler installed by an interpreter only runs if
 * the program itself calls raise(SIGINT).
 *
 * Signal numbers follow the common POSIX assignment; they are only
 * ever compared within this libc (no OS object carries them).
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_SIGNAL_H
#define _WINCE_LIBCMIN_SIGNAL_H

#ifdef __cplusplus
extern "C" {
#endif

typedef volatile int sig_atomic_t;
typedef void (*__wince_sighandler_t)(int);

#define SIG_DFL ((__wince_sighandler_t)0)
#define SIG_IGN ((__wince_sighandler_t)1)
#define SIG_ERR ((__wince_sighandler_t)-1)

#define SIGHUP 1
#define SIGINT 2
#define SIGQUIT 3
#define SIGILL 4
#define SIGTRAP 5
#define SIGABRT 6
#define SIGBUS 7
#define SIGFPE 8
#define SIGKILL 9
#define SIGUSR1 10
#define SIGSEGV 11
#define SIGUSR2 12
#define SIGPIPE 13
#define SIGALRM 14
#define SIGTERM 15
#define SIGSTKFLT 16
#define SIGCHLD 17
#define SIGCONT 18
#define SIGSTOP 19
#define SIGTSTP 20
#define SIGTTIN 21
#define SIGTTOU 22
#define SIGURG 23
#define SIGXCPU 24
#define SIGXFSZ 25
#define SIGVTALRM 26
#define SIGPROF 27
#define SIGWINCH 28
#define SIGIO 29
#define SIGPWR 30
#define SIGSYS 31

__wince_sighandler_t signal(int sig, __wince_sighandler_t handler);
int raise(int sig);

/* sigaction over the same synchronous handler table: sa_mask and
 * sa_flags are accepted and ignored (nothing is delivered
 * asynchronously, so there is nothing to mask and no restart
 * semantics to honour).  SA_RESETHAND is honoured by raise(). */
typedef struct __wince_sigset {
  unsigned long __bits[4];
} sigset_t;
struct sigaction {
  __wince_sighandler_t sa_handler;
  sigset_t sa_mask;
  int sa_flags;
};
#define SA_NOCLDSTOP 1
#define SA_NOCLDWAIT 2
#define SA_SIGINFO 4
#define SA_ONSTACK 0x08000000
#define SA_RESTART 0x10000000
#define SA_NODEFER 0x40000000
#define SA_RESETHAND 0x80000000
int sigemptyset(sigset_t *set);
int sigfillset(sigset_t *set);
int sigaddset(sigset_t *set, int sig);
int sigdelset(sigset_t *set, int sig);
int sigismember(const sigset_t *set, int sig);
int sigaction(int sig, const struct sigaction *act,
              struct sigaction *oldact);

#ifdef __cplusplus
}
#endif
#endif
