//===-- WinCE implementation of sem_open -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX extension surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/ext.cpp), which carries the
// emulation semantics and their stated limits.

#include "src/semaphore/sem_open.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "hdr/types/sem_t.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(sem_t *, sem_open, (const char *name, int oflag, ...)) {
__builtin_va_list ap;
  __builtin_va_start(ap, oflag);
  unsigned int mode = 0;
  unsigned int value = 0;
  if (oflag & 0x40) { // O_CREAT
    mode = __builtin_va_arg(ap, unsigned int);
    value = __builtin_va_arg(ap, unsigned int);
  }
  __builtin_va_end(ap);
  int error = 0;
  void *sem = wince::ext::sem_open_impl(name, oflag, mode, value, &error);
  if (sem == nullptr)
    libc_errno = error;
  return static_cast<sem_t *>(sem);
}

} // namespace LIBC_NAMESPACE_DECL
