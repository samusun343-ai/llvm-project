//===-- Definition of type tzname_t ---------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_TYPES_TZNAME_T_H
#define LLVM_LIBC_TYPES_TZNAME_T_H

// The type of the POSIX tzname object.  hdrgen emits objects as
// "extern <object_type> <name>;", which cannot spell an array
// declarator, so the array lives in this typedef.
typedef char *tzname_t[2];

#endif // LLVM_LIBC_TYPES_TZNAME_T_H
