//===-- WinCE implementation of _timezone ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// MSVC mirror of the POSIX variable; tz_publish keeps both
// // in step (weak reference from tz.cpp, so referencing the
// // mirror alone does not pull the time zone engine in).

#include "src/time/_timezone.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_VARIABLE(long, _timezone) = 0;

// Private weak-hook target for tz_publish (tz.cpp); see _tzname.cpp.
extern "C" long *__wince_timezone_mirror(void) { return &_timezone; }

} // namespace LIBC_NAMESPACE_DECL
