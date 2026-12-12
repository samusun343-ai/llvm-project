//===-- WinCE error translation ---------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// GetLastError -> errno translation, in one place.  OS-layer wrappers
// return the translated errno value; entrypoints store it into
// libc_errno (wrappers never set errno themselves).
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_ERRNO_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_ERRNO_H

#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {

// Translate a Win32 error code (from GetLastError) to an errno value.
int errno_from_win32(DWORD code);

// Translate the current GetLastError() value.
int last_errno();

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_ERRNO_H
