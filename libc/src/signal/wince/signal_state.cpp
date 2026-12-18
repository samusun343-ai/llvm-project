//===-- WinCE synchronous signal state -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/signal/wince/signal_state.h"

#include "hdr/errno_macros.h"
#include "hdr/types/siginfo_t.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/macros/config.h"
#include "src/stdlib/abort_utils.h"

extern "C" [[noreturn]] void __wince_exit_process(int code);
// Cooperative job control (posix2_debug.cpp): default SIGSTOP
// family stops this process at a checkpoint until SIGCONT.
extern "C" __attribute__((weak)) void __wince_posix2_stop_self(int sig);
extern "C" __attribute__((weak)) void *__wince_altstack_top();
extern "C" __attribute__((weak)) void __wince_altstack_leave();
extern "C" __attribute__((weak)) int __wince_partial_sigqueue_take(
    int sig, int *value, int32_t *pid, uint32_t *uid, int *code);
// Call handler(sig, info, nullptr) on an alternate stack top.
// ARM AAPCS: r0=handler r1=sig r2=info r3=top.
#if defined(__thumb__)
__attribute__((naked)) static void call_on_altstack(
    void (*handler)(int, void *, void *), int sig, void *info,
    void *top) {
  __asm__ volatile(
      "push {r4, lr}\n"
      "mov r4, sp\n"
      "mov sp, r3\n"
      "adds r3, r0, #0\n"
      "adds r0, r1, #0\n"
      "adds r1, r2, #0\n"
      "movs r2, #0\n"
      "blx r3\n"
      "mov sp, r4\n"
      "pop {r4, pc}\n");
}
#elif defined(__arm__)
__attribute__((naked)) static void call_on_altstack(
    void (*handler)(int, void *, void *), int sig, void *info,
    void *top) {
  __asm__ volatile(
      "push {r4, lr}\n"
      "mov r4, sp\n"
      "mov sp, r3\n"
      "mov r3, r0\n"
      "mov r0, r1\n"
      "mov r1, r2\n"
      "mov r2, #0\n"
      "blx r3\n"
      "mov sp, r4\n"
      "pop {r4, pc}\n");
}
#else
static void call_on_altstack(void (*handler)(int, void *, void *),
                             int sig, void *info, void *top) {
  (void)top;
  handler(sig, info, nullptr);
}
#endif

namespace LIBC_NAMESPACE_DECL {
namespace wince {

SignalHandler signal_handlers[NSIG];
int signal_flags[NSIG];
sigset_t signal_sa_masks[NSIG];
thread_local sigset_t signal_mask{};
thread_local sigset_t signal_pending{};

int signal_raise(int sig) {
  if (!signal_valid(sig))
    return EINVAL;
  if (signal_catchable(sig) && sigset_contains(signal_mask, sig)) {
    sigset_add(signal_pending, sig);
    return 0;
  }
  SignalHandler handler = signal_handlers[sig];
  if (handler == SIG_IGN)
    return 0;
  if (handler != SIG_DFL) {
    int flags = signal_flags[sig];
    sigset_t sa_mask = signal_sa_masks[sig];
    // Keep the handler installed (BSD semantics), which is what
    // interpreter SIGINT hooks want, unless SA_RESETHAND was set.
    if ((flags & SA_RESETHAND) != 0) {
      signal_handlers[sig] = SIG_DFL;
      signal_flags[sig] = 0;
      signal_sa_masks[sig] = sigset_t{};
    }
    // Block sa_mask plus (unless SA_NODEFER) the signal itself
    // while the handler runs; deliver anything that pends.
    sigset_t saved_mask = signal_mask;
    for (int s = 1; s < NSIG; ++s)
      if (sigset_contains(sa_mask, s))
        sigset_add(signal_mask, s);
    if ((flags & SA_NODEFER) == 0)
      sigset_add(signal_mask, sig);
    siginfo_t info{};
    info.si_signo = sig;
    info.si_code = 0; // SI_USER
    if (__wince_partial_sigqueue_take != nullptr) {
      int value = 0;
      int32_t sender = 0;
      uint32_t uid = 0;
      int code = 0;
      if (__wince_partial_sigqueue_take(sig, &value, &sender, &uid,
                                        &code)) {
        info.si_code = code;
        info.si_pid = sender;
        info.si_uid = uid;
        info.si_value.sival_int = value;
        info.si_status = value;
      }
    }
    using SigactionHandler = void (*)(int, siginfo_t *, void *);
    auto *sa_handler = reinterpret_cast<SigactionHandler>(
        reinterpret_cast<void *>(handler));
    void *alt_top = nullptr;
    if ((flags & SA_ONSTACK) != 0 && __wince_altstack_top != nullptr)
      alt_top = __wince_altstack_top();
    if (alt_top != nullptr) {
      // SA_ONSTACK: the handler really runs on the alternate
      // stack (sp switched for the call, restored after).
      if ((flags & SA_SIGINFO) != 0)
        call_on_altstack(
            reinterpret_cast<void (*)(int, void *, void *)>(sa_handler),
            sig, &info, alt_top);
      else
        call_on_altstack(
            reinterpret_cast<void (*)(int, void *, void *)>(
                reinterpret_cast<void *>(handler)),
            sig, nullptr, alt_top);
      if (__wince_altstack_leave != nullptr)
        __wince_altstack_leave();
    } else if ((flags & SA_SIGINFO) != 0) {
      sa_handler(sig, &info, nullptr);
    } else {
      handler(sig);
    }
    signal_mask = saved_mask;
    for (int s = 1; s < NSIG; ++s) {
      if (sigset_contains(signal_pending, s) &&
          !sigset_contains(signal_mask, s)) {
        sigset_remove(signal_pending, s);
        signal_raise(s);
      }
    }
    return 0;
  }
  switch (sig) {
  case SIGCHLD:
  case SIGURG:
  case SIGWINCH:
  case SIGCONT:
    return 0; // Default action is to ignore.
  case SIGSTOP:
  case SIGTSTP:
  case SIGTTIN:
  case SIGTTOU:
    // Default action is to stop.  Without posix2 linked there is
    // no checkpoint machinery, so this degrades to ignore rather
    // than the old terminate-by-default.
    if (__wince_posix2_stop_self != nullptr)
      __wince_posix2_stop_self(sig);
    return 0;
  case SIGABRT:
    abort_utils::abort();
  default:
    ::RaiseException(0xE0000000u + static_cast<DWORD>(sig), 0, 0, nullptr);
    __wince_exit_process(128 + sig);
  }
}

int signal_mask_update(int how, const sigset_t *set, sigset_t *oldset) {
  if (set != nullptr && how != SIG_BLOCK && how != SIG_UNBLOCK &&
      how != SIG_SETMASK)
    return EINVAL;
  if ((set != nullptr &&
       !buffer_accessible(set, sizeof(sigset_t), /*writable=*/false)) ||
      (oldset != nullptr &&
       !buffer_accessible(oldset, sizeof(sigset_t), /*writable=*/true)))
    return EFAULT;
  if (oldset != nullptr)
    *oldset = signal_mask;
  if (set == nullptr)
    return 0;
  for (int sig = 1; sig < NSIG; ++sig) {
    if (!signal_catchable(sig))
      continue; // SIGKILL/SIGSTOP can never be blocked.
    bool in_set = sigset_contains(*set, sig);
    if (how == SIG_BLOCK && in_set)
      sigset_add(signal_mask, sig);
    else if (how == SIG_UNBLOCK && in_set)
      sigset_remove(signal_mask, sig);
    else if (how == SIG_SETMASK) {
      if (in_set)
        sigset_add(signal_mask, sig);
      else
        sigset_remove(signal_mask, sig);
    }
  }
  // Deliver pending signals that are no longer blocked.
  for (int sig = 1; sig < NSIG; ++sig) {
    if (sigset_contains(signal_pending, sig) &&
        !sigset_contains(signal_mask, sig)) {
      sigset_remove(signal_pending, sig);
      signal_raise(sig);
    }
  }
  return 0;
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
