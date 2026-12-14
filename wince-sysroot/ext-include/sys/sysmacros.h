/*===-- sys/sysmacros.h - WinCE minimal libc -----------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*/
/* Device-number encoding for dev_t (64-bit, sys/types.h): the major
 * number occupies the high 32 bits, the minor the low 32 bits.
 * WinCE has no device files, so st_dev/st_rdev values only need to
 * round-trip through major()/minor()/makedev() within a process;
 * the split above guarantees that for 32-bit major/minor pairs. */
#ifndef _WINCE_LIBCMIN_SYS_SYSMACROS_H
#define _WINCE_LIBCMIN_SYS_SYSMACROS_H

#include <sys/types.h> /* dev_t */

#ifdef __cplusplus
extern "C" {
#endif

#define major(dev) ((unsigned int)(((dev_t)(dev) >> 32) & 0xffffffffu))
#define minor(dev) ((unsigned int)((dev_t)(dev) & 0xffffffffu))
#define makedev(maj, min)                                                      \
  ((dev_t)(((dev_t)(unsigned int)(maj) << 32) | (unsigned int)(min)))

#ifdef __cplusplus
}
#endif
#endif /* _WINCE_LIBCMIN_SYS_SYSMACROS_H */
