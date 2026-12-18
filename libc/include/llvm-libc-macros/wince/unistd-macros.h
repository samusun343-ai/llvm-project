//===-- WinCE unistd.h macros ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Values match libc-min (the surface this port replaces) so
// constants seen by libc++, OSS and samples do not change across
// the migration.  See design/libc-migration.md stage L3.
//

#ifndef LLVM_LIBC_MACROS_WINCE_UNISTD_MACROS_H
#define LLVM_LIBC_MACROS_WINCE_UNISTD_MACROS_H

#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4

/* lockf commands; values are the cmd numbering partial_lock.cpp
   (partial_lockf) implements: F_ULOCK unlocks, F_LOCK blocks,
   F_TLOCK fails with EACCES instead of blocking, F_TEST probes. */
#define F_ULOCK 0
#define F_LOCK 1
#define F_TLOCK 2
#define F_TEST 3

/* pathconf names (libc-min numbering, not Linux). */
#define _PC_PATH_MAX 0
#define _PC_NAME_MAX 1

/* sysconf names (libc-min numbering, not Linux). */
#define _SC_PAGESIZE 0
#define _SC_PAGE_SIZE _SC_PAGESIZE
#define _SC_OPEN_MAX 1
#define _SC_CLK_TCK 2
#define _SC_IOV_MAX 3
/* Contract additions (Rust std, rust/std-full-report.md 5.2);
   numbering matches the libc crate BASE-ADD constants. */
#define _SC_NPROCESSORS_ONLN 4
#define _SC_NPROCESSORS_CONF 5
#define _SC_HOST_NAME_MAX 6
#define _SC_GETPW_R_SIZE_MAX 7
#define _SC_THREAD_STACK_MIN 8
#define _SC_PHYS_PAGES 9
#define _SC_AVPHYS_PAGES 10
#define HOST_NAME_MAX 255
#define PIPE_BUF 512

#define _POSIX_VERSION 200809L
#define _POSIX_TIMERS 200809L
#define _POSIX_MONOTONIC_CLOCK 200809L

#endif // LLVM_LIBC_MACROS_WINCE_UNISTD_MACROS_H
