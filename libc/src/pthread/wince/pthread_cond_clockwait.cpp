//===-- WinCE implementation of pthread_cond_clockwait ------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L4 (design/libc-migration.md): thin entrypoint over the
// WinCE OS layer (src/__support/threads/wince/), which carries the
// libc-min pthread semantics.

#include "src/pthread/pthread_cond_clockwait.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"
#include "src/__support/threads/wince/pthread_impl.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, pthread_cond_clockwait, (::pthread_cond_t *__restrict cond, ::pthread_mutex_t *__restrict mutex, ::clockid_t clock_id, const ::timespec *__restrict abstime)) {
  return wince::pthread_impl::pthread_cond_clockwait(cond, mutex, clock_id, abstime);
}

} // namespace LIBC_NAMESPACE_DECL
