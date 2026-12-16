//===-- WinCE implementation of popen -------------------------*- C++ -*-===//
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

#include "src/stdio/popen.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "src/__support/File/wince/file.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(::FILE *, popen, (const char *command, const char *mode)) {
int fd = -1;
  void *run = nullptr;
  int rc = wince::ext::popen_impl(command, mode, &fd, &run);
  if (rc != 0) {
    libc_errno = rc;
    return nullptr;
  }
  auto result = LIBC_NAMESPACE::create_file_from_fd(fd, mode);
  if (!result.has_value()) {
    libc_errno = result.error();
    return nullptr;
  }
  wince::ext::popen_stream_register(result.value(), run);
  return reinterpret_cast<::FILE *>(result.value());
}

} // namespace LIBC_NAMESPACE_DECL
