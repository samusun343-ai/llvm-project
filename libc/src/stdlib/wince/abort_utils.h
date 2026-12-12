//===-- WinCE internal header for abort -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// No SIGABRT delivery on WinCE.  Raise a distinctive exception so a
// debugger/QEMU sees it, then terminate with 128+SIGABRT.  stdio is
// flushed by the atexit flush handler only on the exit path; abort
// deliberately does not run atexit handlers, matching libc-min
// (which flushed stdio but ran no handlers).  The flush here goes
// through fd 2 diagnostics only; buffered FILE data may be lost,
// as with a desktop abort.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_STDLIB_WINCE_ABORT_UTILS_H
#define LLVM_LIBC_SRC_STDLIB_WINCE_ABORT_UTILS_H

#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

extern "C" [[noreturn]] void __wince_exit_process(int code);

namespace LIBC_NAMESPACE_DECL {
namespace abort_utils {

[[noreturn]] LIBC_INLINE void abort() {
  ::RaiseException(0xE0000002u, 0, 0, nullptr);
  __wince_exit_process(134); // 128 + SIGABRT, by convention
}

} // namespace abort_utils
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_STDLIB_WINCE_ABORT_UTILS_H
