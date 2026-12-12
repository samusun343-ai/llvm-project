//===-- WinCE implementation of timegm ------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L6: mktime's UTC inverse (OSUtil/wince/tz.cpp), normalising
// the caller's struct as mktime does.

#include "src/time/timegm.h"

#include "src/__support/OSUtil/wince/tz.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(time_t, timegm, (struct tm *tm)) {
  return wince::timegm_impl(tm);
}

} // namespace LIBC_NAMESPACE_DECL
