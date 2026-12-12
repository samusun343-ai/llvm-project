/*===-- sched.h - WinCE minimal libc (Phase 2b) -------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Minimal scheduling surface: sched_yield() (Sleep(0) on the device)
 * plus the policy constants and struct sched_param that pthread.h
 * needs for its attribute functions.  WinCE thread priorities exist
 * (SetThreadPriority) but are not mapped onto POSIX policies yet;
 * sched_get_priority_max/min report the single SCHED_OTHER level.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_SCHED_H
#define _WINCE_LIBCMIN_SCHED_H

#ifdef __cplusplus
extern "C" {
#endif

#define SCHED_OTHER 0
#define SCHED_FIFO 1
#define SCHED_RR 2

struct sched_param {
  int sched_priority;
};

int sched_yield(void);
int sched_get_priority_max(int policy);
int sched_get_priority_min(int policy);

#ifdef __cplusplus
}
#endif
#endif
