//===-- WinCE implementation of tmpnam -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Names live on \Storage Card, the writable volume on the target
// (the libc-min convention).  The tick count plus a counter keeps
// names apart across processes started at different times; this is
// a name generator only, tmpfile() opens exclusively through the
// "x" mode retry loop in its own implementation.

#include "src/stdio/tmpnam.h"

#include "hdr/stdio_macros.h" // L_tmpnam
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"
#include "src/stdio/snprintf.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(char *, tmpnam, (char *s)) {
  static char buffer[L_tmpnam];
  static unsigned counter = 0;
  char *out = s != nullptr ? s : buffer;
  snprintf(out, L_tmpnam, "\\Storage Card\\tmp%lu_%u.tmp",
           static_cast<unsigned long>(::GetTickCount()), counter++);
  return out;
}

} // namespace LIBC_NAMESPACE_DECL
