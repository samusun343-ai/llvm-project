//===-- Definition of macros from sys/random.h --------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L7: flag values are the libc-min ones (the Linux kernel
// numbering), kept so existing WinCE code and the getrandom
// entrypoint agree.  Note they differ from the linux/ variant of
// this header in this tree, where GRND_RANDOM/GRND_NONBLOCK are
// swapped; the device source never blocks, so the distinction is
// not observable in behaviour, only in the constant values.

#ifndef LLVM_LIBC_MACROS_WINCE_SYS_RANDOM_MACROS_H
#define LLVM_LIBC_MACROS_WINCE_SYS_RANDOM_MACROS_H

#define GRND_NONBLOCK 0x0001
#define GRND_RANDOM 0x0002
#define GRND_INSECURE 0x0004

#endif // LLVM_LIBC_MACROS_WINCE_SYS_RANDOM_MACROS_H
