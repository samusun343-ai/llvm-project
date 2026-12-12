//===-- WinCE implementation of an exit function ----------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// There is no ExitProcess export on this device (verified against
// the device-generated coredll.def).  Normal return from
// main/WinMain hands the code back to the loader via crt0, which is
// the primary termination path.  exit() called from inside the
// program cannot return, so __wince_exit_process tries, in order:
//
//   1. TerminateProcess with a pseudo-handle.  Desktop Win32 uses
//      (HANDLE)-1 for the current process; whether WinCE accepts
//      that is unmeasured.  GetCurrentProcess/GetCurrentProcessId
//      do not exist here to ask.
//   2. ExitThread(code).  On the primary thread this is expected to
//      end the process on WinCE, but that too is unmeasured, and
//      from a worker thread it would only end that thread.
//   3. RaiseException, then spin.  Last resort so we never return.
//
// Ported from libc-min/src/exit.c; the strategy stays isolated in
// this one function so dead steps can be deleted once measured.
//
// stdio flushing is not done here: startup/wince registers a flush
// handler with __cxa_atexit at libc init (first registered, so it
// runs last), which covers both exit() and crt0's fini path.
//
//===----------------------------------------------------------------------===//

#include "src/__support/OSUtil/exit.h"

#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/macros/config.h"

#include <stdint.h>

extern "C" [[noreturn]] void __wince_exit_process(int code) {
  ::TerminateProcess(
      reinterpret_cast<LIBC_NAMESPACE::wince::HANDLE>(
          static_cast<intptr_t>(-1)),
      static_cast<LIBC_NAMESPACE::wince::DWORD>(code));
  ::ExitThread(static_cast<LIBC_NAMESPACE::wince::DWORD>(code));
  ::RaiseException(0xE0000001u, 0, 0, nullptr);
  for (;;)
    ::Sleep(0xFFFFFFFFu);
}

namespace LIBC_NAMESPACE_DECL {
namespace internal {

[[noreturn]] void exit(int status) {
  // atexit handlers (including the stdio flush handler) have
  // already run in the exit() entrypoint; close the fd table so
  // file data reaches the device before terminating.
  wince::fd_fini();
  __wince_exit_process(status);
}

} // namespace internal
} // namespace LIBC_NAMESPACE_DECL
