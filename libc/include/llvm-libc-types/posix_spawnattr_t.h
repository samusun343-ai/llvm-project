//===-- Definition of type posix_spawn_file_actions_t ---------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_TYPES_POSIX_SPAWNATTR_T_H
#define LLVM_LIBC_TYPES_POSIX_SPAWNATTR_T_H

typedef struct {
#if defined(__WINCE__)
  // 32 bytes: the contract size with the Rust libc crate
  // ([usize; 8] on this 32-bit target).  Layout is private to
  // src/__support/OSUtil/wince/process.h (SpawnAttr).
  unsigned int __val[8];
#else
  // This data structure will be populated as required.
#endif
} posix_spawnattr_t;

#endif // LLVM_LIBC_TYPES_POSIX_SPAWNATTR_T_H
