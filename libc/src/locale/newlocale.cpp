//===-- Implementation of newlocale ---------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/locale/newlocale.h"
#include "hdr/locale_macros.h"
#include "src/__support/CPP/string_view.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"
#include "src/locale/locale.h"
#if defined(__WINCE__)
#include "src/__support/OSUtil/wince/locale.h"
#endif

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(locale_t, newlocale,
                   (int category_mask, const char *locale_name, locale_t base)) {
#if defined(__WINCE__)
  return wince::newlocale_impl(category_mask, locale_name, base);
#else
  (void)base;
  if (locale_name == nullptr)
    return nullptr;
  cpp::string_view name(locale_name);
  if ((category_mask & ~LC_ALL_MASK) != 0 ||
      (!name.empty() && name != "C" && name != "POSIX"))
    return nullptr;

  return &c_locale;
#endif
}

} // namespace LIBC_NAMESPACE_DECL
