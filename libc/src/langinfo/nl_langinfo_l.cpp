//===-- Implementation of nl_langinfo_l -------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#if defined(__WINCE__)
#include "src/__support/OSUtil/wince/locale.h"
#endif

#include "src/langinfo/nl_langinfo_l.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(char *, nl_langinfo_l, (nl_item item, locale_t locale)) {
#if defined(__WINCE__)
  return wince::nl_langinfo_impl(item, locale);
#else
  (void)item;
  (void)locale;
  return const_cast<char *>("");
#endif
}

} // namespace LIBC_NAMESPACE_DECL
