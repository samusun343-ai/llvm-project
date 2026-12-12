//===-- WinCE implementation of tzset -------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L6 (design/locale.md): POSIX TZ strings, tzfile and the
// device zone, in OSUtil/wince/tz.cpp.

#include "src/time/tzset.h"

#include "src/__support/OSUtil/wince/tz.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(void, tzset, ()) { wince::tzset_impl(); }

} // namespace LIBC_NAMESPACE_DECL
