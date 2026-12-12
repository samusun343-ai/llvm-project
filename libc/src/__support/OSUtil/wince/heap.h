//===-- WinCE heap backing for malloc ---------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Allocator backing for the malloc family entrypoints
// (src/stdlib/wince).  LLVM libc's freelist_heap expects a heap
// region described by linker-script symbols, which a PE image does
// not have; instead this is a self-contained allocator on
// VirtualAlloc arenas, ported from libc-min/src/malloc.c.  Callable
// before __wince_libc_init (crt0 builds argv first) and thread-safe
// via a lazily initialised CRITICAL_SECTION.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_HEAP_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_HEAP_H

#include "src/__support/macros/config.h"

#include <stddef.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {

void *heap_alloc(size_t size);
void *heap_alloc_aligned(size_t alignment, size_t size);
void *heap_realloc(void *ptr, size_t size);
void heap_free(void *ptr);
// Usable size of a heap allocation (for realloc/memalignment).
size_t heap_usable_size(const void *ptr);

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_HEAP_H
