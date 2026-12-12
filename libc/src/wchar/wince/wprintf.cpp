//===-- WinCE implementation of wprintf ------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/wchar/wprintf.h"

#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/stdio/stdout.h"
#include "src/wchar/wince/wide_printf.h"

#include <stdarg.h>

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, wprintf, (const wchar_t *__restrict format, ...)) {
  va_list vlist;
  va_start(vlist, format);
  auto result = wince::wide_printf::vfwprintf_impl(
      reinterpret_cast<::FILE *>(stdout), format, vlist);
  va_end(vlist);
  if (!result.has_value()) {
    libc_errno = result.error();
    return -1;
  }
  return static_cast<int>(result.value());
}

} // namespace LIBC_NAMESPACE_DECL
