//===-- Implementation of setlocale ---------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/locale/setlocale.h"
#include "hdr/locale_macros.h"
#include "src/__support/CPP/string_view.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"
#if defined(__WINCE__)
#include "src/__support/OSUtil/wince/locale.h"
#endif

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(char *, setlocale, (int category, const char *locale_name)) {
#if defined(__WINCE__)
  // Stage L6: built-in C/en_US/ja_JP locales (OSUtil/wince/locale.cpp).
  return wince::setlocale_impl(category, locale_name);
#else
  // Category values are the LC_* constants; on some platforms LC_ALL
  // is 0 and the categories are 1..6, on others LC_ALL is 6 and the
  // categories are 0..5.  Either way the valid set is 0..6.
  if (category < 0 || category > 6)
    return nullptr;

  static char locale_str[] = "C";
  if (locale_name == nullptr)
    return locale_str; // Query: only the "C" locale exists so far.

  cpp::string_view name(locale_name);
  // "" selects the environment locale, which is "C" until locale
  // data lands (migration stage L6 on WinCE); "POSIX" is an alias
  // for "C".
  if (!name.empty() && name != "C" && name != "POSIX")
    return nullptr;

  return locale_str;
#endif
}

} // namespace LIBC_NAMESPACE_DECL
