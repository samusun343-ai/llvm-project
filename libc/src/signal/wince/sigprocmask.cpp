//===-- WinCE implementation of sigprocmask --------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/signal/sigprocmask.h"

#include "hdr/types/sigset_t.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/signal/wince/signal_state.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, sigprocmask,
                   (int how, const sigset_t *set, sigset_t *oldset)) {
  int result = wince::signal_mask_update(how, set, oldset);
  if (result != 0) {
    libc_errno = result;
    return -1;
  }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
