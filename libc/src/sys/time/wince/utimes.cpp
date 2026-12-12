//===-- WinCE implementation of utimes -------------------------*- C++ -*-===//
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

#include "src/sys/time/utimes.h"

#include "src/__support/OSUtil/wince/posix.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "hdr/types/struct_timeval.h"
#include <stdint.h>
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, utimes, (const char *path, const struct timeval times[2])) {
  wince::TimeSpecPair pair[2];
  const wince::TimeSpecPair *arg = nullptr;
  if (times != nullptr) {
    for (int i = 0; i < 2; ++i) {
      pair[i].sec = times[i].tv_sec;
      pair[i].nsec = static_cast<int32_t>(times[i].tv_usec * 1000);
    }
    arg = pair;
  }
  int rc = wince::utimens_at(wince::AT_FDCWD_VALUE, path, arg);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
