//===-- Macros defined in netdb.h header file --------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_MACROS_NETDB_MACROS_H
#define LLVM_LIBC_MACROS_NETDB_MACROS_H

// Only WinCE generates netdb.h so far (stage L5); another OS
// enabling it must add its own branch with its AI_/NI_/EAI_ values.
#ifdef __WINCE__
#include "wince/netdb-macros.h"
#endif

#endif // LLVM_LIBC_MACROS_NETDB_MACROS_H
