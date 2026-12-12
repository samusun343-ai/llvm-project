//===-- wctrans descriptor mapping ------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC_WCTYPE_WCTRANS_IMPL_H
#define LLVM_LIBC_SRC_WCTYPE_WCTRANS_IMPL_H

#include "hdr/types/wctrans_t.h"
#include "hdr/types/wint_t.h"
#include "src/__support/CPP/string_view.h"
#include "src/__support/macros/attributes.h" // LIBC_INLINE
#include "src/__support/macros/config.h"
#include "src/__support/wctype_utils.h"

namespace LIBC_NAMESPACE_DECL {
namespace internal {

// Descriptor values preserve the libc-min numbering (stage L6).
LIBC_INLINE constexpr wctrans_t WCTRANS_INVALID = 0;
LIBC_INLINE constexpr wctrans_t WCTRANS_TOLOWER = 1;
LIBC_INLINE constexpr wctrans_t WCTRANS_TOUPPER = 2;

LIBC_INLINE constexpr wctrans_t wctrans(const char *property) {
  if (!property)
    return WCTRANS_INVALID;
  cpp::string_view prop(property);
  if (prop == "tolower")
    return WCTRANS_TOLOWER;
  if (prop == "toupper")
    return WCTRANS_TOUPPER;
  return WCTRANS_INVALID;
}

LIBC_INLINE constexpr wint_t towctrans(wint_t c, wctrans_t desc) {
  if (c != static_cast<wint_t>(static_cast<wchar_t>(c)))
    return c;
  if (desc == WCTRANS_TOLOWER)
    return static_cast<wint_t>(tolower(static_cast<wchar_t>(c)));
  if (desc == WCTRANS_TOUPPER)
    return static_cast<wint_t>(toupper(static_cast<wchar_t>(c)));
  return c;
}

} // namespace internal
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_WCTYPE_WCTRANS_IMPL_H
