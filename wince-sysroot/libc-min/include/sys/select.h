/*===-- sys/select.h - WinCE minimal libc (Phase 2c socket) -------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * select()/pselect() over the fd table (src/socket.c): socket fds go
 * to ws2 select, regular files/directories/debug output are always
 * ready in the direction they support (POSIX regular-file semantics).
 * FD_SETSIZE is 1024, matching the fd table size (OPEN_MAX), so
 * every fd the table can hand out is selectable.  The device ws2
 * fd_set holds only 64 sockets per set; src/socket.c polls larger
 * sets in 64-socket chunks.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_SYS_SELECT_H
#define _WINCE_LIBCMIN_SYS_SELECT_H

#include <stddef.h>
#include <stdint.h>
#include <sys/time.h>
#include <time.h> /* struct timespec for pselect */

#ifdef __cplusplus
extern "C" {
#endif

#define FD_SETSIZE 1024

typedef struct fd_set {
  uint32_t __bits[FD_SETSIZE / 32];
} fd_set;

#define FD_ZERO(set)                                                           \
  do {                                                                         \
    for (int __i = 0; __i < FD_SETSIZE / 32; ++__i)                            \
      (set)->__bits[__i] = 0;                                                  \
  } while (0)
#define FD_SET(fd, set)                                                        \
  ((set)->__bits[(fd) / 32] |= (uint32_t)1 << ((fd) % 32))
#define FD_CLR(fd, set)                                                        \
  ((set)->__bits[(fd) / 32] &= ~((uint32_t)1 << ((fd) % 32)))
#define FD_ISSET(fd, set)                                                      \
  (((set)->__bits[(fd) / 32] >> ((fd) % 32)) & 1u)

int select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds,
           struct timeval *timeout);
/* sigmask is accepted and ignored: there are no signals to mask. */
int pselect(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds,
            const struct timespec *timeout, const void *sigmask);

#ifdef __cplusplus
}
#endif
#endif
