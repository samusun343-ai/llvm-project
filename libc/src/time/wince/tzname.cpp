//===-- WinCE implementation of tzname ------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L6: Zone names published by tzset (OSUtil/wince/tz.cpp).
// In its own entrypoint object so referencing it alone does not
// pull the time zone engine in.

#include "src/time/tzname.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

static char utc_name[] = "UTC";

using TznameArray = char *[2];
LLVM_LIBC_VARIABLE(TznameArray, tzname) = {utc_name, utc_name};

} // namespace LIBC_NAMESPACE_DECL
