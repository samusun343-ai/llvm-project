//===-- WinCE implementation of swprintf -----------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The generic swprintf is an ENOSYS stub; this WinCE version is
// real (see wide_printf.h).

#include "src/wchar/swprintf.h"

#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/wchar/wince/wide_printf.h"

#include <stdarg.h>

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, swprintf,
                   (wchar_t *__restrict buffer, size_t bufsz,
                    const wchar_t *__restrict format, ...)) {
  va_list vlist;
  va_start(vlist, format);
  auto result =
      wince::wide_printf::vswprintf_impl(buffer, bufsz, format, vlist);
  va_end(vlist);
  if (!result.has_value()) {
    libc_errno = result.error();
    return -1;
  }
  return static_cast<int>(result.value());
}

} // namespace LIBC_NAMESPACE_DECL
