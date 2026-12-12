//===-- Implementation of freelocale --------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/locale/freelocale.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"
#if defined(__WINCE__)
#include "src/__support/OSUtil/wince/locale.h"
#endif

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(void, freelocale, (locale_t loc)) {
#if defined(__WINCE__)
  wince::freelocale_impl(loc);
#else
  (void)loc;
#endif
}

} // namespace LIBC_NAMESPACE_DECL
