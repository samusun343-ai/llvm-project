//===-- Definition of WinCE stdin -------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// fd 0 of the WinCE fd table: reads EOF by default, or a redirected
// file after __wince_stdio_set_file (see OSUtil/wince/fd.h).
//
//===----------------------------------------------------------------------===//

#include "src/stdio/stdin.h"

#include "hdr/types/FILE.h"

#ifdef LIBC_FULL_BUILD

#include "src/__support/File/wince/file.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

constexpr size_t STDIN_BUFFER_SIZE = 1024;
uint8_t stdin_buffer[STDIN_BUFFER_SIZE];
static WinceFile StdIn(0, stdin_buffer, STDIN_BUFFER_SIZE, _IOFBF, false,
                       File::ModeFlags(File::OpenMode::READ),
                       /*close_on_close=*/false);

LLVM_LIBC_VARIABLE(FILE *, stdin) = reinterpret_cast<FILE *>(&StdIn);

} // namespace LIBC_NAMESPACE_DECL

#else // overlay mode

extern "C" FILE *stdin;

#endif // LIBC_FULL_BUILD
