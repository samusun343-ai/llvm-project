//===-- Implementation of nl_langinfo ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

// Stage L6 on WinCE: built-in C/en_US/ja_JP rows
// (OSUtil/wince/locale.cpp).  Other targets have no locale data
// yet and read every item as the empty string.
#if defined(__WINCE__)
#include "src/__support/OSUtil/wince/locale.h"
#endif

#include "src/langinfo/nl_langinfo.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(char *, nl_langinfo, (nl_item item)) {
#if defined(__WINCE__)
  return wince::nl_langinfo_impl(item, nullptr);
#else
  (void)item;
  return const_cast<char *>("");
#endif
}

} // namespace LIBC_NAMESPACE_DECL
