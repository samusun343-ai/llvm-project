/*===-- sys/uio.h - WinCE minimal libc (Phase 2c socket) ----------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * struct iovec for sendmsg/recvmsg (src/socket.c) and for
 * readv/writev/preadv/pwritev (src/file.c, on top of
 * read/write/pread/pwrite, so they work on files and -- for
 * readv/writev -- sockets alike; preadv/pwritev are regular-file
 * only, like pread/pwrite).  iovcnt is capped at IOV_MAX (1024).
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
ssize_t preadv(int fd, const struct iovec *iov, int iovcnt, off_t offset);
ssize_t pwritev(int fd, const struct iovec *iov, int iovcnt, off_t offset);

#ifdef __cplusplus
}
#endif
#endif
