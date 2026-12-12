//===-- WinCE poll.h macros --------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_MACROS_WINCE_POLL_MACROS_H
#define LLVM_LIBC_MACROS_WINCE_POLL_MACROS_H

// Stage L5: ws2 has no poll export; poll()/ppoll() are translated
// onto select() in the OS layer.  Values match libc-min (and the
// usual asm-generic ones).  POLLERR comes from the exception set;
// EOF shows up as POLLIN with recv() returning 0, so POLLHUP is
// only set together with POLLERR paths.

#define POLLIN 0x0001
#define POLLPRI 0x0002
#define POLLOUT 0x0004
#define POLLERR 0x0008
#define POLLHUP 0x0010
#define POLLNVAL 0x0020
#define POLLRDNORM 0x0040
#define POLLRDBAND 0x0080
#define POLLWRNORM 0x0100
#define POLLWRBAND 0x0200

#endif // LLVM_LIBC_MACROS_WINCE_POLL_MACROS_H
