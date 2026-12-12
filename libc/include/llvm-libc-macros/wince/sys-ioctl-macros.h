//===-- WinCE sys/ioctl.h macros ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Values match libc-min (the surface this port replaces) so
// constants seen by libc++, OSS and samples do not change across
// the migration.  See design/libc-migration.md stage L3.
//

#ifndef LLVM_LIBC_MACROS_WINCE_SYS_IOCTL_MACROS_H
#define LLVM_LIBC_MACROS_WINCE_SYS_IOCTL_MACROS_H

#define FIONREAD 0x4004667fu
#define FIONBIO 0x8004667eu
#define TIOCGWINSZ 0x5413u

#endif // LLVM_LIBC_MACROS_WINCE_SYS_IOCTL_MACROS_H
