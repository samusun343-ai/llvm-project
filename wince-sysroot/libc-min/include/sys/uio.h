/*===-- sys/uio.h - WinCE minimal libc (Phase 2c socket) ----------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * struct iovec for sendmsg/recvmsg (src/socket.c).  readv/writev are
 * implemented in src/socket.c on top of read/write, so they work on
 * files and sockets alike.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_SYS_UIO_H
#define _WINCE_LIBCMIN_SYS_UIO_H

#include <stddef.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

struct iovec {
  void *iov_base;
  size_t iov_len;
};

ssize_t readv(int fd, const struct iovec *iov, int iovcnt);
ssize_t writev(int fd, const struct iovec *iov, int iovcnt);

#ifdef __cplusplus
}
#endif
#endif
