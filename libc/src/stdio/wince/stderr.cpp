//===-- Definition of WinCE stderr ------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// fd 2 of the WinCE fd table: OutputDebugStringW by default,
// unbuffered, or a redirected result file after
// __wince_stdio_set_file.
//
//===----------------------------------------------------------------------===//

#include "src/stdio/stderr.h"

#include "hdr/types/FILE.h"

#ifdef LIBC_FULL_BUILD

#include "src/__support/File/wince/file.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

static WinceFile StdErr(2, nullptr, 0, _IONBF, false,
                        File::ModeFlags(File::OpenMode::APPEND),
                        /*close_on_close=*/false);

LLVM_LIBC_VARIABLE(FILE *, stderr) = reinterpret_cast<FILE *>(&StdErr);

// Private weak-hook target for __wince_libc_fini's flush handler
// (libc/startup/wince/init.cpp).  It must live in this TU: init
// weak-references the hook, and a weak reference to the public
// stream variable itself would create a COFF weak-external
// definition that prevents this TU from being extracted for
// strong references elsewhere in the program.
extern "C" FILE *__wince_stderr_file(void) {
  return reinterpret_cast<FILE *>(&StdErr);
}

} // namespace LIBC_NAMESPACE_DECL


#else // overlay mode

extern "C" FILE *stderr;

#endif // LIBC_FULL_BUILD
