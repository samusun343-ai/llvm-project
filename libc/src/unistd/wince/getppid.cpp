//===-- WinCE implementation of getppid -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The spawning parent's synthetic pid from the spawn descriptor,
// else 1 (launcher unknown; getpid() is also 1 here).

#include "src/unistd/getppid.h"

#include "src/__support/OSUtil/wince/process.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(pid_t, getppid, ()) { return wince::proc_getppid(); }

} // namespace LIBC_NAMESPACE_DECL
