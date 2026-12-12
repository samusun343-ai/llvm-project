/*===-- poll.h - WinCE minimal libc (Phase 2c socket) -------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * poll()/ppoll() translated onto select() in src/socket.c (ws2 has
 * no poll export; checked against the generated ws2.def).  POLLERR
 * comes from the exception set; POLLHUP is reported when a stream
 * socket is readable and a peek shows EOF... in practice EOF shows
 * up as POLLIN with recv() returning 0, so POLLHUP is only set
 * together with POLLERR paths.  See design/socket.md.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_POLL_H
#define _WINCE_LIBCMIN_POLL_H

#include <stddef.h>
#include <time.h> /* struct timespec for ppoll */
#include <sys/select.h> /* FD_SETSIZE/fd_set: poll is built on select */

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned long nfds_t;

struct pollfd {
  int fd;
  short events;
  short revents;
};

#define POLLIN 0x0001
#define POLLPRI 0x0002
#define POLLOUT 0x0004
#define POLLERR 0x0008
#define POLLHUP 0x0010
#define POLLNVAL 0x0020
#define POLLRDNORM 0x0040
#define POLLRDBAND 0x0080
#define POLLWRNORM 0x0100
#define POLLWRBAND 0x0200

int poll(struct pollfd *fds, nfds_t nfds, int timeout);
/* sigmask accepted and ignored (no signals). */
int ppoll(struct pollfd *fds, nfds_t nfds, const struct timespec *timeout,
          const void *sigmask);

#ifdef __cplusplus
}
#endif
#endif
