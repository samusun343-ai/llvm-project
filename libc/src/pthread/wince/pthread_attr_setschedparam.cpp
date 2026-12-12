//===-- WinCE implementation of pthread_attr_setschedparam --------------*- C++ -*-===//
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

#include "src/pthread/pthread_attr_setschedparam.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"
#include "src/__support/threads/wince/pthread_impl.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, pthread_attr_setschedparam, (::pthread_attr_t *__restrict attr, const ::sched_param *__restrict param)) {
  return wince::pthread_impl::pthread_attr_setschedparam(attr, param);
}

} // namespace LIBC_NAMESPACE_DECL
