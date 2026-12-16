//===-- WinCE heap backing for malloc ---------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Self-contained allocator on VirtualAlloc arenas (HeapAlloc family
// exists on the device too; VirtualAlloc was chosen so large
// allocations and arena growth share one mechanism and no
// process-heap semantics are assumed).  First-fit free list with
// boundary-tag coalescing; allocations above the large threshold get
// a dedicated VirtualAlloc region released on free.  Ported from
// libc-min/src/malloc.c; semantics are unchanged.
//
// Block layout (sizes are multiples of 8, header 16 bytes):
//   [size|flags][user_offset] ... user bytes ... [size|flags footer]
// user_offset is the distance from block start to the user pointer
// (16 normally, more for aligned allocation); the word immediately
// before the user pointer always holds it, so free can find the block.
//
// Thread safety: one CRITICAL_SECTION, lazily initialised with an
// InterlockedCompareExchange state machine (no INIT_ONCE on device).
// Callable before __wince_libc_init (crt0 builds argv first).
//
//===----------------------------------------------------------------------===//

#include "src/__support/OSUtil/wince/heap.h"

#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/macros/config.h"
#include "src/string/memory_utils/inline_memcpy.h"

#include <stddef.h>
#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace {

constexpr size_t ARENA_SIZE = 256u * 1024u;
constexpr size_t LARGE_THRESHOLD = 64u * 1024u;
constexpr size_t MIN_BLOCK = 32u;
constexpr size_t FLAG_USED = 1u;
constexpr size_t FLAG_LARGE = 2u;
constexpr size_t SIZE_MASK = ~static_cast<size_t>(7u);

struct Arena {
  Arena *next;
  size_t size; // total bytes including this header
};

Arena *arenas = nullptr;
void *free_list = nullptr; // block starts, next ptr in first payload word

CRITICAL_SECTION heap_lock;
volatile int32_t heap_lock_state = 0; // 0=uninit 1=initing 2=ready

void lock() {
  if (heap_lock_state != 2) {
    if (::InterlockedCompareExchange(&heap_lock_state, 1, 0) == 0) {
      ::InitializeCriticalSection(&heap_lock);
      ::InterlockedExchange(&heap_lock_state, 2);
    } else {
      while (heap_lock_state != 2) {
        // spin: initialisation is a few instructions, single winner
      }
    }
  }
  ::EnterCriticalSection(&heap_lock);
}

void unlock() { ::LeaveCriticalSection(&heap_lock); }

size_t block_size(const void *block) {
  return *static_cast<const size_t *>(block) & SIZE_MASK;
}
bool block_used(const void *block) {
  return (*static_cast<const size_t *>(block) & FLAG_USED) != 0;
}
void set_block(void *block, size_t size, size_t flags) {
  *static_cast<size_t *>(block) = size | flags;
  *reinterpret_cast<size_t *>(static_cast<char *>(block) + size -
                              sizeof(size_t)) = size | flags;
}

size_t round8(size_t n) { return (n + 7u) & ~static_cast<size_t>(7u); }

// Bytes a block must span to serve `size` user bytes at `alignment`
// (alignment <= 8 needs no padding beyond the header).
size_t needed(size_t size, size_t alignment) {
  size_t pad = alignment > 8 ? alignment : 0;
  return round8(16 + pad + size + sizeof(size_t));
}

bool grow_arena(size_t min_block) {
  size_t total = ARENA_SIZE;
  if (min_block + sizeof(Arena) > total)
    total = round8(min_block + sizeof(Arena));
  auto *a = static_cast<Arena *>(::VirtualAlloc(
      nullptr, total, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (a == nullptr)
    return false;
  a->next = arenas;
  a->size = total;
  arenas = a;
  char *block = reinterpret_cast<char *>(a) + sizeof(Arena);
  size_t bsize = total - sizeof(Arena);
  set_block(block, bsize, 0);
  *reinterpret_cast<void **>(block + 16) = free_list;
  free_list = block;
  return true;
}

void *alloc_locked(size_t size, size_t alignment) {
  if (size == 0)
    size = 1;
  // Reject sizes whose block arithmetic would wrap (e.g. SIZE_MAX):
  // needed() adds header, alignment padding, footer and round-up.
  if (alignment > static_cast<size_t>(-1) / 2 ||
      size > static_cast<size_t>(-1) - alignment - 64)
    return nullptr;
  size_t want = needed(size, alignment);

  if (want > LARGE_THRESHOLD && alignment <= 4096) {
    size_t total = round8(16 + (alignment > 8 ? alignment : 0) + size +
                          sizeof(size_t));
    auto *block = static_cast<char *>(::VirtualAlloc(
        nullptr, total, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (block == nullptr)
      return nullptr;
    set_block(block, total, FLAG_USED | FLAG_LARGE);
    uintptr_t user = reinterpret_cast<uintptr_t>(block) + 16;
    if (alignment > 8)
      user = (user + alignment - 1) & ~static_cast<uintptr_t>(alignment - 1);
    *reinterpret_cast<size_t *>(user - sizeof(size_t)) =
        static_cast<size_t>(user - reinterpret_cast<uintptr_t>(block));
    return reinterpret_cast<void *>(user);
  }

  for (int attempt = 0; attempt < 2; ++attempt) {
    void **link = &free_list;
    while (*link != nullptr) {
      char *block = static_cast<char *>(*link);
      size_t bsize = block_size(block);
      if (bsize >= want) {
        if (bsize - want >= MIN_BLOCK) {
          // split: tail stays free, replaces this entry
          char *tail = block + want;
          set_block(tail, bsize - want, 0);
          *reinterpret_cast<void **>(tail + 16) =
              *reinterpret_cast<void **>(block + 16);
          *link = tail;
          set_block(block, want, FLAG_USED);
        } else {
          *link = *reinterpret_cast<void **>(block + 16);
          set_block(block, bsize, FLAG_USED);
        }
        uintptr_t user = reinterpret_cast<uintptr_t>(block) + 16;
        if (alignment > 8)
          user =
              (user + alignment - 1) & ~static_cast<uintptr_t>(alignment - 1);
        *reinterpret_cast<size_t *>(user - sizeof(size_t)) =
            static_cast<size_t>(user - reinterpret_cast<uintptr_t>(block));
        return reinterpret_cast<void *>(user);
      }
      link = reinterpret_cast<void **>(block + 16);
    }
    if (!grow_arena(want))
      return nullptr;
  }
  return nullptr;
}

void free_locked(void *ptr) {
  if (ptr == nullptr)
    return;
  size_t offset =
      *reinterpret_cast<size_t *>(static_cast<char *>(ptr) - sizeof(size_t));
  char *block = static_cast<char *>(ptr) - offset;
  size_t flags = *reinterpret_cast<size_t *>(block);
  size_t bsize = flags & SIZE_MASK;
  if (flags & FLAG_LARGE) {
    ::VirtualFree(block, 0, MEM_RELEASE);
    return;
  }
  // Coalesce with physical neighbours inside the same arena, then
  // unlink any free-list entries absorbed by the merge.
  Arena *owner = nullptr;
  for (Arena *a = arenas; a != nullptr; a = a->next) {
    if (block >= reinterpret_cast<char *>(a) + sizeof(Arena) &&
        block < reinterpret_cast<char *>(a) + a->size) {
      owner = a;
      break;
    }
  }
  char *start = block;
  size_t total = bsize;
  if (owner != nullptr) {
    char *arena_end = reinterpret_cast<char *>(owner) + owner->size;
    char *next = block + bsize;
    if (next < arena_end && !block_used(next))
      total += block_size(next);
    if (block > reinterpret_cast<char *>(owner) + sizeof(Arena)) {
      size_t prev_footer =
          *reinterpret_cast<size_t *>(block - sizeof(size_t));
      if ((prev_footer & FLAG_USED) == 0) {
        start = block - (prev_footer & SIZE_MASK);
        total += prev_footer & SIZE_MASK;
      }
    }
  }
  void **link = &free_list;
  while (*link != nullptr) {
    char *entry = static_cast<char *>(*link);
    if (entry >= start && entry < start + total)
      *link = *reinterpret_cast<void **>(entry + 16);
    else
      link = reinterpret_cast<void **>(entry + 16);
  }
  set_block(start, total, 0);
  *reinterpret_cast<void **>(start + 16) = free_list;
  free_list = start;
}

} // namespace

void *heap_alloc(size_t size) {
  lock();
  void *p = alloc_locked(size, 8);
  unlock();
  return p;
}

void *heap_alloc_aligned(size_t alignment, size_t size) {
  lock();
  void *p = alloc_locked(size, alignment);
  unlock();
  return p;
}

void heap_free(void *ptr) {
  if (ptr == nullptr)
    return;
  lock();
  free_locked(ptr);
  unlock();
}

size_t heap_usable_size(const void *ptr) {
  size_t offset = *reinterpret_cast<const size_t *>(
      static_cast<const char *>(ptr) - sizeof(size_t));
  const char *block = static_cast<const char *>(ptr) - offset;
  return block_size(block) - offset - sizeof(size_t);
}

void *heap_realloc(void *ptr, size_t size) {
  if (ptr == nullptr)
    return heap_alloc(size);
  if (size == 0) {
    heap_free(ptr);
    return nullptr;
  }
  size_t capacity = heap_usable_size(ptr);
  if (size <= capacity)
    return ptr;
  void *fresh = heap_alloc(size);
  if (fresh == nullptr)
    return nullptr;
  inline_memcpy(fresh, ptr, capacity < size ? capacity : size);
  heap_free(ptr);
  return fresh;
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
