//===-- WinCE implementation of vswprintf ----------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/wchar/vswprintf.h"

#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/wchar/wince/wide_printf.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, vswprintf,
                   (wchar_t *__restrict buffer, size_t bufsz,
                    const wchar_t *__restrict format, va_list vlist)) {
  auto result =
      wince::wide_printf::vswprintf_impl(buffer, bufsz, format, vlist);
  if (!result.has_value()) {
    libc_errno = result.error();
    return -1;
  }
  return static_cast<int>(result.value());
}

} // namespace LIBC_NAMESPACE_DECL
