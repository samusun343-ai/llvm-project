//===-- WinCE sys/prctl.h macros ----------------------------------------------===//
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

#ifndef LLVM_LIBC_MACROS_WINCE_SYS_PRCTL_MACROS_H
#define LLVM_LIBC_MACROS_WINCE_SYS_PRCTL_MACROS_H

#define PR_SET_PDEATHSIG 1
#define PR_GET_PDEATHSIG 2
#define PR_GET_DUMPABLE 3
#define PR_SET_DUMPABLE 4
#define PR_GET_KEEPCAPS 7
#define PR_SET_KEEPCAPS 8
#define PR_GET_NAME 16
#define PR_SET_NAME 15
#define PR_GET_TID_ADDRESS 39

#endif // LLVM_LIBC_MACROS_WINCE_SYS_PRCTL_MACROS_H
