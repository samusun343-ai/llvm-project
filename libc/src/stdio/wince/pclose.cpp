//===-- WinCE implementation of pclose -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX extension surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/ext.cpp), which carries the
// emulation semantics and their stated limits.

#include "src/stdio/pclose.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/File/file.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, pclose, (::FILE *stream)) {
void *run = wince::ext::popen_stream_take(stream);
  if (run == nullptr) {
    libc_errno = EINVAL;
    return -1;
  }
  // Flush first: a writing popen stream may hold buffered data
  // that fd_close alone would drop before the shell reads it.
  reinterpret_cast<LIBC_NAMESPACE::File *>(stream)->flush();
  int fd = LIBC_NAMESPACE::get_fileno(
      reinterpret_cast<LIBC_NAMESPACE::File *>(stream));
  if (fd >= 0)
    wince::fd_close(fd);
  int status = 0;
  int rc = wince::ext::pclose_impl(run, &status);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return status;
}

} // namespace LIBC_NAMESPACE_DECL
