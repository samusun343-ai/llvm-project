/*===-- sys/times.h - WinCE minimal libc ---------------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*/
/* Process times.  WinCE exposes no per-process CPU accounting and
 * there are no child processes to reap, so tms_utime carries the
 * monotonic elapsed time since the first times()/clock() call (the
 * same approximation clock_gettime(CLOCK_PROCESS_CPUTIME_ID) makes,
 * src/time.c) and the other fields are zero.  Units are clock ticks
 * at sysconf(_SC_CLK_TCK) == 1000 (milliseconds). */
#ifndef _WINCE_LIBCMIN_SYS_TIMES_H
#define _WINCE_LIBCMIN_SYS_TIMES_H

#include <sys/types.h> /* clock_t */

#ifdef __cplusplus
extern "C" {
#endif

struct tms {
  clock_t tms_utime;
  clock_t tms_stime;
  clock_t tms_cutime;
  clock_t tms_cstime;
};

clock_t times(struct tms *buf);

#ifdef __cplusplus
}
#endif
#endif /* _WINCE_LIBCMIN_SYS_TIMES_H */
