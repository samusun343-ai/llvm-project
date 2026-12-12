//===-- WinCE implementation of wcsftime ----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/wchar/wcsftime.h"

#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/OSUtil/wince/tz.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(size_t, wcsftime,
                   (wchar_t *__restrict s, size_t maxsize,
                    const wchar_t *__restrict format,
                    const struct tm *__restrict tm)) {
  // Wide form of the L6 strftime engine: the format and result
  // cross the UTF-16/UTF-8 boundary (internal encoding is
  // UTF-8), exactly as libc-min did through wcstombs/mbstowcs.
  const uint16_t *wide_fmt = reinterpret_cast<const uint16_t *>(format);
  size_t fmt_cap = ::__wince_utf16_to_utf8_len(wide_fmt) + 1;
  char *fmt = static_cast<char *>(wince::heap_alloc(fmt_cap));
  if (fmt == nullptr)
    return 0;
  ::__wince_utf16_to_utf8(fmt, fmt_cap, wide_fmt);
  size_t cap = maxsize * 4 + 64;
  char *out = static_cast<char *>(wince::heap_alloc(cap));
  if (out == nullptr) {
    wince::heap_free(fmt);
    return 0;
  }
  size_t len = wince::strftime_impl(out, cap, fmt, tm, nullptr);
  wince::heap_free(fmt);
  if (len == 0) {
    wince::heap_free(out);
    return 0;
  }
  size_t units = ::__wince_utf8_to_utf16_len(out);
  if (units >= maxsize) {
    wince::heap_free(out);
    return 0;
  }
  ::__wince_utf8_to_utf16(reinterpret_cast<uint16_t *>(s), maxsize, out);
  wince::heap_free(out);
  return units;
}

} // namespace LIBC_NAMESPACE_DECL
