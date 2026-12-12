//===-- WinCE implementation of _snprintf ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdio/_snprintf.h"

#include "src/stdio/_vsnprintf.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, _snprintf,
                   (char *__restrict str, size_t count,
                    const char *__restrict format, ...)) {
  va_list ap;
  va_start(ap, format);
  int rc = LIBC_NAMESPACE::_vsnprintf(str, count, format, ap);
  va_end(ap);
  return rc;
}

} // namespace LIBC_NAMESPACE_DECL
