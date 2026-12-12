//===-- WinCE wide printf over printf_core ---------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Upstream swprintf is an ENOSYS stub and the wprintf family does
// not exist yet.  On WinCE (2-byte wchar_t, UTF-8 internal
// encoding) the wide family is implemented by converting the
// format to UTF-8 and running printf_core, whose %ls/%lc handling
// already speaks UTF-16 units.  In a wide format, bare %s/%c mean
// wide (C99), so they are rewritten to %ls/%lc; %hs/%hc stay
// narrow, which printf_core already treats as narrow.  Ported
// from libc-min/src/stdio.c (design/libc-migration.md stage L2).

#ifndef LLVM_LIBC_SRC_WCHAR_WINCE_WIDE_PRINTF_H
#define LLVM_LIBC_SRC_WCHAR_WINCE_WIDE_PRINTF_H

#include "hdr/errno_macros.h"
#include "hdr/func/free.h"
#include "hdr/func/malloc.h"
#include "hdr/types/FILE.h"
#include "hdr/types/size_t.h"
#include "hdr/types/wchar_t.h"
#include "src/__support/File/file.h"
#include "src/__support/arg_list.h"
#include "src/__support/error_or.h"
#include "src/__support/macros/config.h"
#include "src/__support/wchar/mbstate.h"
#include "src/__support/wchar/mbsnrtowcs.h"
#include "src/__support/wchar/wcsnrtombs.h"
#include "src/stdio/printf_core/error_mapper.h"
#include "src/stdio/printf_core/vasprintf_internal.h"

#include <stdarg.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace wide_printf {

inline size_t wide_len(const wchar_t *s) {
  size_t n = 0;
  while (s[n] != 0)
    ++n;
  return n;
}

// Convert a wide format string to a malloc'd UTF-8 format with
// bare %s/%c rewritten to %ls/%lc.  Nullptr on error (errno value
// in *error).
inline char *convert_format(const wchar_t *format, int *error) {
  size_t flen = wide_len(format);
  auto *utf8 = static_cast<char *>(::malloc(flen * 4 + 1));
  if (utf8 == nullptr) {
    *error = ENOMEM;
    return nullptr;
  }
  internal::mbstate state;
  const wchar_t *src = format;
  auto converted =
      internal::wcsnrtombs(utf8, &src, SIZE_MAX, flen * 4 + 1, &state);
  if (!converted.has_value()) {
    ::free(utf8);
    *error = converted.error();
    return nullptr;
  }
  size_t fmt_bytes = converted.value();
  utf8[fmt_bytes] = '\0';

  auto *rewritten = static_cast<char *>(::malloc(fmt_bytes * 2 + 1));
  if (rewritten == nullptr) {
    ::free(utf8);
    *error = ENOMEM;
    return nullptr;
  }
  size_t ri = 0;
  for (size_t i = 0; i < fmt_bytes; ++i) {
    rewritten[ri++] = utf8[i];
    if (utf8[i] != '%' || i + 1 >= fmt_bytes)
      continue;
    if (utf8[i + 1] == '%') {
      rewritten[ri++] = utf8[++i];
      continue;
    }
    // Copy flags/width/precision/length modifiers, remembering
    // whether an 'l' or 'h' modifier was present.
    bool has_l = false;
    bool has_h = false;
    size_t j = i + 1;
    for (; j < fmt_bytes; ++j) {
      char c = utf8[j];
      bool is_spec_char =
          (c >= '0' && c <= '9') || c == '#' || c == '-' || c == ' ' ||
          c == '+' || c == '\'' || c == '.' || c == '*' || c == '$' ||
          c == 'h' || c == 'l' || c == 'q' || c == 'j' || c == 'z' ||
          c == 't' || c == 'L';
      if (!is_spec_char)
        break;
      if (c == 'l')
        has_l = true;
      if (c == 'h')
        has_h = true;
    }
    for (size_t k = i + 1; k < j; ++k)
      rewritten[ri++] = utf8[k];
    if (j < fmt_bytes) {
      char conv = utf8[j];
      if ((conv == 's' || conv == 'c') && !has_l && !has_h)
        rewritten[ri++] = 'l';
      rewritten[ri++] = conv;
      i = j;
    } else {
      i = j - 1;
    }
  }
  rewritten[ri] = '\0';
  ::free(utf8);
  return rewritten;
}

// Format into a malloc'd wide string.  Returns the wide length
// (excluding the terminator) or an errno value; *out is set on
// success and freed by the caller with free().
inline ErrorOr<size_t> format_to_wide(wchar_t **out, const wchar_t *format,
                                      va_list vlist) {
  int error = 0;
  char *fmt = convert_format(format, &error);
  if (fmt == nullptr)
    return Error(error);
  internal::ArgList args(vlist);
  char *narrow = nullptr;
  auto result = printf_core::vasprintf_internal(&narrow, fmt, args);
  ::free(fmt);
  if (!result.has_value())
    return Error(printf_core::internal_error_to_errno(result.error()));
  // Convert the UTF-8 result back to wide units.
  internal::mbstate state;
  const char *src = narrow;
  auto wide_count =
      internal::mbsnrtowcs(nullptr, &src, SIZE_MAX, SIZE_MAX, &state);
  if (!wide_count.has_value()) {
    ::free(narrow);
    return Error(wide_count.error());
  }
  auto *wide = static_cast<wchar_t *>(
      ::malloc((wide_count.value() + 1) * sizeof(wchar_t)));
  if (wide == nullptr) {
    ::free(narrow);
    return Error(ENOMEM);
  }
  state = internal::mbstate();
  src = narrow;
  auto written = internal::mbsnrtowcs(wide, &src, SIZE_MAX,
                                      wide_count.value() + 1, &state);
  ::free(narrow);
  if (!written.has_value()) {
    ::free(wide);
    return Error(written.error());
  }
  wide[written.value()] = 0;
  *out = wide;
  return written.value();
}

inline ErrorOr<size_t> vswprintf_impl(wchar_t *buffer, size_t bufsz,
                                      const wchar_t *format, va_list vlist) {
  wchar_t *wide = nullptr;
  auto result = format_to_wide(&wide, format, vlist);
  if (!result.has_value())
    return result;
  size_t len = result.value();
  if (len >= bufsz) {
    // Does not fit (including the terminator): the caller reports
    // a negative return; keep the buffer NUL-terminated.
    if (bufsz > 0) {
      for (size_t i = 0; i + 1 < bufsz; ++i)
        buffer[i] = wide[i];
      buffer[bufsz - 1] = 0;
    }
    ::free(wide);
    return Error(EOVERFLOW);
  }
  for (size_t i = 0; i <= len; ++i)
    buffer[i] = wide[i];
  ::free(wide);
  return len;
}

inline ErrorOr<size_t> vfwprintf_impl(::FILE *stream, const wchar_t *format,
                                      va_list vlist) {
  wchar_t *wide = nullptr;
  auto result = format_to_wide(&wide, format, vlist);
  if (!result.has_value())
    return result;
  size_t len = result.value();
  auto write_result = reinterpret_cast<File *>(stream)->write(wide, len);
  ::free(wide);
  if (write_result.has_error())
    return Error(write_result.error);
  if (write_result.value < len)
    return Error(EIO);
  return len;
}

} // namespace wide_printf
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC_WCHAR_WINCE_WIDE_PRINTF_H
