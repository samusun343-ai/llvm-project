//===-- WinCE implementation of timezone ----------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L6: Seconds west of UTC for the standard zone, set by tzset.
// In its own entrypoint object so referencing it alone does not
// pull the time zone engine in.

#include "src/time/timezone.h"

#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {


LLVM_LIBC_VARIABLE(long, timezone) = 0;

} // namespace LIBC_NAMESPACE_DECL
