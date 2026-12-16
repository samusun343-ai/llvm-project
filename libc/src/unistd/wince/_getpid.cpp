//===-- WinCE implementation of _getpid -----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// MSVC/POSIX name over the WinCE OS layer; identical value to
// getpid (the synthetic registry pid; the device has no
// GetCurrentProcessId).

#include "src/unistd/_getpid.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/process.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, _getpid, ()) {
  return wince::proc_self_pid();
}

} // namespace LIBC_NAMESPACE_DECL
