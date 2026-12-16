//===-- WinCE sys/signalfd.h macros ----------------------------------------------===//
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

#ifndef LLVM_LIBC_MACROS_WINCE_SYS_SIGNALFD_MACROS_H
#define LLVM_LIBC_MACROS_WINCE_SYS_SIGNALFD_MACROS_H

#define SFD_CLOEXEC 02000000
#define SFD_NONBLOCK 04000

#endif // LLVM_LIBC_MACROS_WINCE_SYS_SIGNALFD_MACROS_H
