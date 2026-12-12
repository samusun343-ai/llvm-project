//===-- WinCE implementation of _vsnprintf --------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/stdio/_vsnprintf.h"

#include "src/__support/CPP/limits.h"
#include "src/__support/arg_list.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/stdio/printf_core/core_structs.h"
#include "src/stdio/printf_core/error_mapper.h"
#include "src/stdio/printf_core/printf_main.h"
#include "src/stdio/printf_core/writer.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, _vsnprintf,
                   (char *__restrict str, size_t count,
                    const char *__restrict format, va_list ap)) {
  // MSVC truncation semantics, which differ from C99 vsnprintf:
  // if the output does not fit (including the NUL), the buffer
  // holds the first count bytes with NO terminating NUL and the
  // return value is -1.  A DropOverflowBuffer of exactly count
  // bytes (vsnprintf uses count - 1) gives that directly.
  if (count == 0)
    return -1;
  internal::ArgList args(ap);
  printf_core::DropOverflowBuffer wb(str, count);
  printf_core::Writer writer(wb);
#ifdef LIBC_COPT_PRINTF_MODULAR
  LIBC_INLINE_ASM(".reloc ., BFD_RELOC_NONE, __printf_float");
  auto ret_val = printf_core::printf_main_modular(&writer, format, args);
#else
  auto ret_val = printf_core::printf_main(&writer, format, args);
#endif
  if (!ret_val.has_value()) {
    libc_errno = printf_core::internal_error_to_errno(ret_val.error());
    return -1;
  }
  if (ret_val.value() >= count)
    return -1; // truncated: no NUL, per MSVC
  str[ret_val.value()] = '\0';
  return static_cast<int>(ret_val.value());
}

} // namespace LIBC_NAMESPACE_DECL
