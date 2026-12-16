//===-- WinCE spawn.h macros -----------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX_SPAWN_* values are the contract with the Rust libc crate
// (rust/std-full-report.md 5.1).  RESETIDS/SETPGROUP(0)/SETSIGDEF/
// SETSIGMASK/USEVFORK are honoured or vacuously true on WinCE;
// SETSID/SETSCHEDPARAM/SETSCHEDULER make posix_spawn fail with
// ENOSYS.  See src/__support/OSUtil/wince/process.h.

#ifndef LLVM_LIBC_MACROS_WINCE_SPAWN_MACROS_H
#define LLVM_LIBC_MACROS_WINCE_SPAWN_MACROS_H

#define POSIX_SPAWN_RESETIDS 1
#define POSIX_SPAWN_SETPGROUP 2
#define POSIX_SPAWN_SETSIGDEF 4
#define POSIX_SPAWN_SETSIGMASK 8
#define POSIX_SPAWN_SETSCHEDPARAM 16
#define POSIX_SPAWN_SETSCHEDULER 32
#define POSIX_SPAWN_USEVFORK 64
#define POSIX_SPAWN_SETSID 128

#endif // LLVM_LIBC_MACROS_WINCE_SPAWN_MACROS_H
