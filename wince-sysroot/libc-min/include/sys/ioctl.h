/*===-- sys/ioctl.h - WinCE minimal libc --------------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Only the requests this libc can honour are defined (src/posix.c):
 * FIONBIO toggles O_NONBLOCK (real on sockets, recorded on files,
 * same as fcntl F_SETFL), FIONREAD reports bytes available on a
 * regular file (size - position) or socket.  TIOCGWINSZ is defined
 * so terminal-aware code compiles; there is no terminal, so it
 * always fails with ENOTTY.  Request values are the Winsock
 * FIONBIO/FIONREAD values for the socket case; they are only ever
 * compared inside this libc.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_SYS_IOCTL_H
#define _WINCE_LIBCMIN_SYS_IOCTL_H

#ifdef __cplusplus
extern "C" {
#endif

#define FIONREAD 0x4004667fu
#define FIONBIO 0x8004667eu
#define TIOCGWINSZ 0x5413u

struct winsize {
  unsigned short ws_row;
  unsigned short ws_col;
  unsigned short ws_xpixel;
  unsigned short ws_ypixel;
};

int ioctl(int fd, unsigned long request, ...);

#ifdef __cplusplus
}
#endif
#endif
