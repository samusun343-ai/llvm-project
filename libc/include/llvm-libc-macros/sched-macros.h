//===-- Macros defined in sched.h header file -----------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_MACROS_SCHED_MACROS_H
#define LLVM_LIBC_MACROS_SCHED_MACROS_H

#if defined(__WINCE__)
#include "wince/sched-macros.h"
#elif defined(__linux__)
#include "linux/sched-macros.h"
#endif

#endif // LLVM_LIBC_MACROS_SCHED_MACROS_H
