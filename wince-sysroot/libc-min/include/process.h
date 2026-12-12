/*===-- process.h - WinCE minimal libc (MSVC-compat surface) ------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Only _getpid is provided.  _beginthread/_beginthreadex/
 * _endthreadex are deliberately NOT declared: their contract is
 * an OS thread HANDLE usable with WaitForSingleObject/CloseHandle,
 * and a pthread-backed fake handle would silently break that.
 * Use pthread_create (pthread.h) or CreateThread (windows.h).
 * See design/msvc.md.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_PROCESS_H
#define _WINCE_LIBCMIN_PROCESS_H

#ifdef __cplusplus
extern "C" {
#endif

int _getpid(void);

#ifdef __cplusplus
}
#endif
#endif
