//===-- Definition of WinCE time macros ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Clock ids match the libc-min values this port replaces (and the
// common POSIX assignment), NOT the desktop-Windows extension header
// (windows/time-macros-ext.h swaps CLOCK_REALTIME/CLOCK_MONOTONIC).
// The values are only ever compared inside the libc; no OS object
// carries them.  See design/libc-migration.md stage L2.

#ifndef LLVM_LIBC_MACROS_WINCE_TIME_MACROS_H
#define LLVM_LIBC_MACROS_WINCE_TIME_MACROS_H

#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define CLOCK_MONOTONIC_RAW 1
#define CLOCK_PROCESS_CPUTIME_ID 2
#define CLOCK_THREAD_CPUTIME_ID 3

#define CLOCKS_PER_SEC 1000000


#define TIMER_ABSTIME 1
#define ITIMER_REAL 0
#define ITIMER_VIRTUAL 1
#define ITIMER_PROF 2

#endif // LLVM_LIBC_MACROS_WINCE_TIME_MACROS_H
