//===-- Implementation of iswxdigit_l ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

// Classification/conversion is the same in every built-in locale
// (UTF-8 world; stage L6, design/locale.md), so the locale argument
// does not change the result.

#include "src/wctype/iswxdigit_l.h"
#include "src/__support/common.h"
#include "src/__support/wctype_utils.h"
#include "hdr/types/wint_t.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, iswxdigit_l, (wint_t c, locale_t)) {
  return internal::isxdigit(static_cast<wchar_t>(c));
}

} // namespace LIBC_NAMESPACE_DECL
