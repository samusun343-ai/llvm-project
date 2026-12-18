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

[[maybe_unused]] constexpr size_t ARENA_SIZE = 256u * 1024u;
[[maybe_unused]] constexpr size_t LARGE_THRESHOLD = 64u * 1024u;
[[maybe_unused]] constexpr size_t MIN_BLOCK = 32u;
[[maybe_unused]] constexpr size_t FLAG_USED = 1u;
[[maybe_unused]] constexpr size_t FLAG_LARGE = 2u;
[[maybe_unused]] constexpr size_t SIZE_MASK = ~static_cast<size_t>(7u);

struct Arena {
  Arena *next;
  size_t size; // total bytes including this header
};

Arena *arenas = nullptr;
void *free_list = nullptr; // block starts, next ptr in first payload word
// Dedicated VirtualAlloc (large) blocks, singly linked through the
// spare header word at block+8.  Tracked so __wince_heap_owns can
// tell this image's large blocks from another image's: both are
// VirtualAlloc bases with identical headers, so the block bytes
// alone cannot distinguish them.
void *large_list = nullptr;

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
    *reinterpret_cast<void **>(block + 8) = large_list;
    large_list = block;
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
    void **link = &large_list;
    while (*link != nullptr && *link != block)
      link = reinterpret_cast<void **>(static_cast<char *>(*link) + 8);
    if (*link == block)
      *link = *reinterpret_cast<void **>(block + 8);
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

bool owns_locked(const void *ptr) {
  const char *p = static_cast<const char *>(ptr);
  for (Arena *a = arenas; a != nullptr; a = a->next) {
    if (p >= reinterpret_cast<char *>(a) + sizeof(Arena) &&
        p < reinterpret_cast<char *>(a) + a->size)
      return true;
  }
  // Large block: the offset word is part of the allocation's own
  // header area in every image (same layout), so reading it is
  // safe for any heap pointer; identity comes from the registry.
  size_t offset =
      *reinterpret_cast<const size_t *>(p - sizeof(size_t));
  if (offset < 16 || offset > 16 + 4096)
    return false;
  const char *block = p - offset;
  for (void *entry = large_list; entry != nullptr;
       entry = *reinterpret_cast<void **>(static_cast<char *>(entry) + 8)) {
    if (entry == block)
      return true;
  }
  return false;
}

} // namespace

// Cross-image heap delegation (unwind_hub.h): in a DLL, crt0_dll.c
// defines these bridges and allocation goes to the exe heap, so a
// block allocated in one image can be freed in another (the Rust
// panic payload / exception object path).  Weak: the exe has no
// bridge definition and always uses its own heap.  free/realloc/
// usable_size delegate only for exe-heap-owned pointers (checked
// in the exe), so blocks allocated before hub discovery stay with
// this image's heap.  The bridges are consulted without holding
// this image's heap lock, so lock ordering never nests.
extern "C" {
__attribute__((weak)) int __wince_heap_alloc_delegate(size_t size,
                                                      size_t alignment,
                                                      void **out);
__attribute__((weak)) int __wince_heap_realloc_delegate(void *ptr,
                                                        size_t size,
                                                        void **out);
__attribute__((weak)) int __wince_heap_free_delegate(void *ptr);
__attribute__((weak)) int __wince_heap_usable_delegate(const void *ptr,
                                                       size_t *out);

// Ownership query for the exe hub wrappers (crt0.c).  The pointer
// must be a heap pointer from some image of this toolchain.
int __wince_heap_owns(const void *ptr) {
  if (ptr == nullptr)
    return 0;
  lock();
  bool owned = owns_locked(ptr);
  unlock();
  return owned ? 1 : 0;
}
} // extern "C"

void *heap_alloc(size_t size) {
  void *delegated = nullptr;
  if (__wince_heap_alloc_delegate != nullptr &&
      __wince_heap_alloc_delegate(size, 8, &delegated))
    return delegated;
  lock();
  void *p = alloc_locked(size, 8);
  unlock();
  return p;
}

void *heap_alloc_aligned(size_t alignment, size_t size) {
  void *delegated = nullptr;
  if (__wince_heap_alloc_delegate != nullptr &&
      __wince_heap_alloc_delegate(size, alignment, &delegated))
    return delegated;
  lock();
  void *p = alloc_locked(size, alignment);
  unlock();
  return p;
}

void heap_free(void *ptr) {
  if (ptr == nullptr)
    return;
  if (__wince_heap_free_delegate != nullptr &&
      __wince_heap_free_delegate(ptr))
    return;
  lock();
  free_locked(ptr);
  unlock();
}

size_t heap_usable_size(const void *ptr) {
  size_t delegated = 0;
  if (__wince_heap_usable_delegate != nullptr &&
      __wince_heap_usable_delegate(ptr, &delegated))
    return delegated;
  size_t offset = *reinterpret_cast<const size_t *>(
      static_cast<const char *>(ptr) - sizeof(size_t));
  const char *block = static_cast<const char *>(ptr) - offset;
  return block_size(block) - offset - sizeof(size_t);
}

// Hub delegation targets for crt0.c.  memalign/malloc_usable_size
// entrypoints are only pulled into an image when referenced, so the
// exe hub must not weak-reference them: they stay null in a typical
// Rust exe and HAS_HEAP would never be reported.  These wrappers
// live in this TU, which is pulled whenever malloc is.
extern "C" void *__wince_heap_alloc_aligned(size_t alignment, size_t size) {
  return heap_alloc_aligned(alignment, size);
}

extern "C" size_t __wince_heap_usable(const void *ptr) {
  return heap_usable_size(ptr);
}

// Same reasoning for malloc/free/realloc themselves, with a
// sharper edge: a weak reference to a public entrypoint does not
// merely stay null in COFF/LLD, it creates a weak-external
// definition that satisfies the symbol, so the archive member
// defining malloc is never extracted and every strong reference
// in the program binds to address 0 (measured: hello from
// d44d1640 on called malloc at 0 and wedged).  crt0 therefore
// weak-references only these private wrappers, which resolve
// whenever this TU is pulled in by a strong malloc reference.
extern "C" void *__wince_heap_malloc(size_t size) {
  return heap_alloc(size);
}

extern "C" void *__wince_heap_realloc(void *ptr, size_t size) {
  return heap_realloc(ptr, size);
}

extern "C" void __wince_heap_free(void *ptr) { heap_free(ptr); }

void *heap_realloc(void *ptr, size_t size) {
  if (ptr == nullptr)
    return heap_alloc(size);
  if (size == 0) {
    heap_free(ptr);
    return nullptr;
  }
  void *delegated = nullptr;
  if (__wince_heap_realloc_delegate != nullptr &&
      __wince_heap_realloc_delegate(ptr, size, &delegated))
    return delegated;
  // Not exe-owned (or no hub): own realloc below.  heap_alloc /
  // heap_free still delegate as appropriate, so the block may
  // migrate to the exe heap; that is safe because every later
  // free/realloc ownership-checks first.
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
