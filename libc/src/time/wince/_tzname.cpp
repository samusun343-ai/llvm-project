//===-- WinCE implementation of _tzname -----------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// MSVC mirror of tzname; see _timezone.

#include "src/time/_tzname.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

static char utc_name[] = "UTC";

using TznameArray = char *[2];
LLVM_LIBC_VARIABLE(TznameArray, _tzname) = {utc_name, utc_name};

// Private weak-hook target for tz_publish (tz.cpp): weak-
// referencing the public _tzname variable there would create a
// COFF weak-external definition that prevents this TU from being
// extracted for strong _tzname references elsewhere.
extern "C" char **__wince_tzname_mirror(void) { return _tzname; }

} // namespace LIBC_NAMESPACE_DECL
