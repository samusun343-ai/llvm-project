//===-- WinCE implementation of IO utils ------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/__support/OSUtil/wince/io.h"

#include "src/__support/CPP/string_view.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

void write_to_stderr(cpp::string_view msg) {
  // Best effort: if fd 2 is not open yet (very early startup), the
  // fd table defaults still describe it as DEBUG_OUT after fd_init;
  // before that the write simply fails and is dropped.
  (void)wince::fd_write(2, msg.data(), msg.size());
}

} // namespace LIBC_NAMESPACE_DECL
