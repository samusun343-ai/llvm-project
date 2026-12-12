//===-- WinCE implementation of __pthread_cleanup_push ------------------*- C++ -*-===//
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

#include "src/pthread/__pthread_cleanup_push.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"
#include "src/__support/threads/wince/pthread_impl.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(void, __pthread_cleanup_push, (::__pthread_cleanup_buffer * buffer, ::__pthread_tss_dtor_t routine, void * arg)) {
  wince::pthread_impl::__pthread_cleanup_push(buffer, routine, arg);
}

} // namespace LIBC_NAMESPACE_DECL
