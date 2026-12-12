//===-- Implementation of towctrans_l ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

// Classification/conversion is the same in every built-in locale
// (UTF-8 world; stage L6, design/locale.md), so the locale argument
// does not change the result.

#include "src/wctype/towctrans_l.h"
#include "hdr/types/wctrans_t.h"
#include "hdr/types/wint_t.h"
#include "src/__support/common.h"
#include "src/wctype/wctrans_impl.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(wint_t, towctrans_l,
                   (wint_t c, wctrans_t desc, locale_t)) {
  return internal::towctrans(c, desc);
}

} // namespace LIBC_NAMESPACE_DECL
