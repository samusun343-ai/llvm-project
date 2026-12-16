//===-- WinCE semaphore.h macros ----------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Linux-compatible values: the sysroot publishes the POSIX/Linux
// numbering the Rust libc crate and portable C code expect, and
// the OS layer implements those semantics (design/posix.md).

#ifndef LLVM_LIBC_MACROS_WINCE_SEMAPHORE_MACROS_H
#define LLVM_LIBC_MACROS_WINCE_SEMAPHORE_MACROS_H

#define SEM_FAILED ((sem_t *)0)
#define SEM_VALUE_MAX 32767

#endif // LLVM_LIBC_MACROS_WINCE_SEMAPHORE_MACROS_H
