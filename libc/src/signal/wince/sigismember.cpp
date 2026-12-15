//===-- WinCE implementation of sigismember -------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/signal/sigismember.h"

#include "hdr/errno_macros.h"
#include "hdr/types/sigset_t.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/signal/wince/signal_state.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, sigismember, (const sigset_t *set, int sig)) {
  if (set == nullptr || sig <= 0 || sig > int(8 * sizeof(sigset_t))) {
    libc_errno = EINVAL;
    return -1;
  }
  return static_cast<int>(
      (set->__signals[(sig - 1) / 32] >> ((sig - 1) % 32)) & 1ul);
}

} // namespace LIBC_NAMESPACE_DECL
