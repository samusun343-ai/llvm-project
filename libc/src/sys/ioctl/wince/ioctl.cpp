//===-- WinCE implementation of ioctl -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L3 (design/libc-migration.md): thin entrypoint over the
// WinCE OS layer (src/__support/OSUtil/wince/), which carries the
// libc-min file.c/posix.c semantics.

#include "src/sys/ioctl/ioctl.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/posix.h"
#include "hdr/errno_macros.h"
#include <stdint.h>
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

// Weak hook into the socket layer (stage L5), as in the fd
// table: ioctl-only programs do not pull it (or ws2) in.  A
// SOCKET fd can only exist when that layer is linked.
extern "C" __attribute__((weak)) int __wince_socket_fionread(uintptr_t sock,
                                                              int *bytes_out);

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, ioctl, (int fd, unsigned long request, ...)) {

  __builtin_va_list ap;
  __builtin_va_start(ap, request);
  void *arg = __builtin_va_arg(ap, void *);
  __builtin_va_end(ap);
  if (!wince::fd_is_open(fd)) {
    libc_errno = EBADF;
    return -1;
  }
  switch (request) {
  case 0x8004667eu: { // FIONBIO
    if (arg == nullptr) {
      libc_errno = EINVAL;
      return -1;
    }
    auto flags = wince::fd_flags(fd);
    if (!flags.has_value()) {
      libc_errno = flags.error();
      return -1;
    }
    int next = *static_cast<const int *>(arg) != 0
                   ? flags.value() | wince::O_NONBLOCK_V
                   : flags.value() & ~wince::O_NONBLOCK_V;
    int rc = wince::fd_setfl(fd, next);
    if (rc != 0) {
      libc_errno = rc;
      return -1;
    }
    return 0;
  }
  case 0x4004667fu: { // FIONREAD
    if (arg == nullptr) {
      libc_errno = EINVAL;
      return -1;
    }
    if (wince::fd_kind(fd) == wince::FdKind::FILE) {
      auto pos = wince::fd_seek(fd, 0, 1);
      wince::StatResult st;
      int rc = wince::stat_fd(fd, &st);
      if (!pos.has_value() || rc != 0) {
        libc_errno = pos.has_value() ? rc : pos.error();
        return -1;
      }
      int64_t avail = st.size - pos.value();
      *static_cast<int *>(arg) = avail > 0 ? static_cast<int>(avail) : 0;
      return 0;
    }
    if (wince::fd_kind(fd) == wince::FdKind::SOCKET &&
        __wince_socket_fionread != nullptr) {
      auto sock = wince::fd_socket(fd);
      if (!sock.has_value()) {
        libc_errno = sock.error();
        return -1;
      }
      int rc = __wince_socket_fionread(sock.value(),
                                       static_cast<int *>(arg));
      if (rc != 0) {
        libc_errno = rc;
        return -1;
      }
      return 0;
    }
    *static_cast<int *>(arg) = 0;
    return 0;
  }
  case 0x5413u: // TIOCGWINSZ: no terminal on this device
    libc_errno = ENOTTY;
    return -1;
  default:
    // Unknown request on a non-terminal: ENOTTY, as Linux reports.
    libc_errno = ENOTTY;
    return -1;
  }
}

} // namespace LIBC_NAMESPACE_DECL
