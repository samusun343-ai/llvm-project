//===-- Definition of WinCE sched macros --------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Policy numbers match the libc-min values this port replaces.
// WinCE thread priorities exist but are not mapped onto POSIX
// policies; sched_get_priority_max/min report the single
// SCHED_OTHER level (0) for every known policy.

#ifndef LLVM_LIBC_MACROS_WINCE_SCHED_MACROS_H
#define LLVM_LIBC_MACROS_WINCE_SCHED_MACROS_H

#define SCHED_OTHER 0
#define SCHED_FIFO 1
#define SCHED_RR 2

#endif // LLVM_LIBC_MACROS_WINCE_SCHED_MACROS_H
