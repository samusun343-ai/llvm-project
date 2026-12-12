//===-- WinCE implementation of fcntl -------------------------*- C++ -*-===//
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

#include "src/fcntl/fcntl.h"

#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/posix.h"
#include "hdr/errno_macros.h"
#include "hdr/types/struct_flock.h"
#include <stdint.h>
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, fcntl, (int fd, int cmd, ...)) {

  if (!wince::fd_is_open(fd)) {
    libc_errno = EBADF;
    return -1;
  }
  __builtin_va_list ap;
  __builtin_va_start(ap, cmd);
  void *argp = __builtin_va_arg(ap, void *);
  __builtin_va_end(ap);
  int arg = static_cast<int>(reinterpret_cast<intptr_t>(argp));
  switch (cmd) {
  case 0: // F_DUPFD
  case 1030: { // F_DUPFD_CLOEXEC (no exec)
    auto result = wince::fd_dup(fd, arg, -1);
    if (!result.has_value()) {
      libc_errno = result.error();
      return -1;
    }
    return result.value();
  }
  case 1: // F_GETFD
    return 0;
  case 2: // F_SETFD: FD_CLOEXEC accepted, no observable effect
    return 0;
  case 3: { // F_GETFL
    auto flags = wince::fd_flags(fd);
    if (!flags.has_value()) {
      libc_errno = flags.error();
      return -1;
    }
    return flags.value();
  }
  case 4: { // F_SETFL
    int rc = wince::fd_setfl(fd, arg);
    if (rc != 0) {
      libc_errno = rc;
      return -1;
    }
    return 0;
  }
  case 5: { // F_GETLK: no other process's locks are visible
    auto *fl = static_cast<struct flock *>(argp);
    if (fl == nullptr) {
      libc_errno = EINVAL;
      return -1;
    }
    fl->l_type = 2; // F_UNLCK
    return 0;
  }
  case 6: // F_SETLK
  case 7: { // F_SETLKW (never blocks: process-local table)
    auto *fl = static_cast<struct flock *>(argp);
    if (fl == nullptr) {
      libc_errno = EINVAL;
      return -1;
    }
    int64_t start = fl->l_start;
    if (fl->l_whence == 1) { // SEEK_CUR
      auto pos = wince::fd_seek(fd, 0, 1);
      if (!pos.has_value()) {
        libc_errno = pos.error();
        return -1;
      }
      start += pos.value();
    } else if (fl->l_whence == 2) { // SEEK_END
      wince::StatResult st;
      int rc = wince::stat_fd(fd, &st);
      if (rc != 0) {
        libc_errno = rc;
        return -1;
      }
      start += st.size;
    } else if (fl->l_whence != 0) {
      libc_errno = EINVAL;
      return -1;
    }
    int rc = wince::fd_record_lock(fd, fl->l_type, start, fl->l_len);
    if (rc != 0) {
      libc_errno = rc;
      return -1;
    }
    return 0;
  }
  default:
    libc_errno = EINVAL;
    return -1;
  }
}

} // namespace LIBC_NAMESPACE_DECL
