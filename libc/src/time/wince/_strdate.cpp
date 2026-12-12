//===-- WinCE implementation of _strdate ----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7 (design/libc-migration.md): MSVC/POSIX name over the WinCE OS
// layer, libc-min semantics.

#include "src/time/_strdate.h"

#include "src/__support/OSUtil/wince/tz.h"
#include "src/__support/time/wince/clock_impl.h"
#include "hdr/types/struct_tm.h"
#include "hdr/types/time_t.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(char *, _strdate, (char *buf)) {
  // "%m/%d/%y" in local time; buf must hold at least 9 bytes.
  time_t t = static_cast<time_t>(wince::realtime_ns() / 1000000000);
  struct tm tmv;
  wince::localtime_r_impl(&t, &tmv);
  wince::strftime_impl(buf, 9, "%m/%d/%y", &tmv, nullptr);
  return buf;
}

} // namespace LIBC_NAMESPACE_DECL
