/*===-- sys/random.h - WinCE minimal libc --------------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*/
/* Entropy from the device CSPRNG entry point (rand_s, coredll
 * @2655), the same source std::random_device and mkstemp use.
 * Implemented in src/stdlib.c.  There is no blocking pool to wait
 * for, so GRND_NONBLOCK is accepted and has no observable effect;
 * GRND_RANDOM likewise selects the same device source. */
#ifndef _WINCE_LIBCMIN_SYS_RANDOM_H
#define _WINCE_LIBCMIN_SYS_RANDOM_H

#include <stddef.h>
#include <sys/types.h> /* ssize_t */

#ifdef __cplusplus
extern "C" {
#endif

#define GRND_NONBLOCK 0x0001
#define GRND_RANDOM 0x0002
#define GRND_INSECURE 0x0004

/* Fill buf with buflen random bytes.  Like the BSD original,
 * buflen above 256 fails with EIO.  Returns 0 on success, -1 with
 * errno set on failure. */
int getentropy(void *buf, size_t buflen);

/* Linux-style: returns the number of bytes filled (always buflen
 * on success, since the device source never blocks or runs dry),
 * or -1 with errno set.  Unknown flag bits fail with EINVAL. */
ssize_t getrandom(void *buf, size_t buflen, unsigned int flags);

#ifdef __cplusplus
}
#endif
#endif /* _WINCE_LIBCMIN_SYS_RANDOM_H */
