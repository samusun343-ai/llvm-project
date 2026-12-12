//===-- Implementation of wctype_l ------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

// Classification/conversion is the same in every built-in locale
// (UTF-8 world; stage L6, design/locale.md), so the locale argument
// does not change the result.

#include "hdr/types/wctype_t.h"
#include "src/__support/common.h"
#include "src/__support/wctype_impl.h"
#include "src/wctype/wctype_l.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(wctype_t, wctype_l,
                   (const char *property, locale_t)) {
  return internal::wctype(property);
}

} // namespace LIBC_NAMESPACE_DECL
