//===-- WinCE implementation of getrandom ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7: getrandom over the device CSPRNG.

#include "src/sys/random/getrandom.h"

#include "src/__support/OSUtil/wince/posix.h"
#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(ssize_t, getrandom, (void *buf, size_t buflen, unsigned int flags)) {
  // Device CSPRNG (rand_s) via the OS layer; it never blocks
  // or runs dry, so GRND_NONBLOCK/GRND_RANDOM/GRND_INSECURE all
  // select the same source and success always fills buflen.
  // Flag values are the libc-min ones (GRND_NONBLOCK=1,
  // GRND_RANDOM=2, GRND_INSECURE=4; wince sys-random macros).
  if (flags & ~0x7u) {
    libc_errno = EINVAL;
    return -1;
  }
  if (buf == nullptr && buflen > 0) {
    libc_errno = EFAULT;
    return -1;
  }
  int rc = wince::get_entropy(buf, buflen);
  if (rc != 0) {
    libc_errno = rc;
    return -1;
  }
  return static_cast<ssize_t>(buflen);
}

} // namespace LIBC_NAMESPACE_DECL
