//===-- Implementation for mbrtowc function ---------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/__support/wchar/mbrtowc.h"
#include "hdr/errno_macros.h"
#include "hdr/types/size_t.h"
#include "hdr/types/wchar_t.h"
#include "src/__support/common.h"
#include "src/__support/error_or.h"
#include "src/__support/macros/config.h"
#include "src/__support/wchar/character_converter.h"
#include "src/__support/wchar/mbstate.h"

namespace LIBC_NAMESPACE_DECL {
namespace internal {

ErrorOr<size_t> mbrtowc(wchar_t *__restrict pwc, const char *__restrict src_ptr,
                        size_t max_src_bytes, mbstate *__restrict ps) {
#ifdef __WINCE__
  // wchar_t is 2 bytes (UTF-16): a supplementary code point is
  // delivered as a surrogate pair.  The high surrogate is returned
  // with the byte count; the low surrogate stays pending in the
  // state and is delivered by the next call consuming no input
  // (return 0).  Matches the libc-min semantics this port replaces
  // (design/libc-migration.md stage L2).
  static_assert(sizeof(wchar_t) == 2);
  if (ps->total_bytes == mbstate::PENDING_LOW_SURROGATE) {
    if (pwc != nullptr)
      *pwc = static_cast<wchar_t>(ps->partial);
    ps->partial = 0;
    ps->bytes_stored = 0;
    ps->total_bytes = 0;
    return size_t(0);
  }
  if (src_ptr == nullptr) {
    ps->partial = 0;
    ps->bytes_stored = 0;
    ps->total_bytes = 0;
    return size_t(0);
  }
#endif
  CharacterConverter char_conv(ps);
  if (!char_conv.isValidState())
    return Error(EINVAL);
  if (src_ptr == nullptr)
    return 0;
  size_t i = 0;
  // Reading in bytes until we have a complete wc or error
  for (; i < max_src_bytes && !char_conv.isFull(); ++i) {
    int err = char_conv.push(static_cast<char8_t>(src_ptr[i]));
    // Encoding error
    if (err == EILSEQ)
      return Error(err);
  }
#ifdef __WINCE__
  uint8_t sequence_bytes = ps->total_bytes;
#endif
  auto wc = char_conv.pop_utf32();
  if (wc.has_value()) {
#ifdef __WINCE__
    char32_t code_point = wc.value();
    // Reject overlong forms, UTF-8-encoded surrogates and values
    // past U+10FFFF, which CharacterConverter alone accepts.
    static constexpr char32_t MIN_VALUE_PER_UTF8_LEN[] = {0, 0x80, 0x800,
                                                          0x10000};
    if (sequence_bytes == 0 ||
        code_point < MIN_VALUE_PER_UTF8_LEN[sequence_bytes - 1] ||
        code_point > 0x10FFFF ||
        (code_point >= 0xD800 && code_point <= 0xDFFF))
      return Error(EILSEQ);
    if (code_point > 0xFFFF) {
      char32_t rest = code_point - 0x10000;
      if (pwc != nullptr)
        *pwc = static_cast<wchar_t>(0xD800 + (rest >> 10));
      ps->partial = 0xDC00 + (rest & 0x3FF);
      ps->bytes_stored = 0;
      ps->total_bytes = mbstate::PENDING_LOW_SURROGATE;
      return i;
    }
    if (pwc != nullptr)
      *pwc = static_cast<wchar_t>(code_point);
#else
    if (pwc != nullptr)
      *pwc = wc.value();
#endif
    // null terminator -> return 0
    if (wc.value() == L'\0')
      return 0;
    return i;
  }
  // Incomplete but potentially valid
  return -2;
}

} // namespace internal

} // namespace LIBC_NAMESPACE_DECL
