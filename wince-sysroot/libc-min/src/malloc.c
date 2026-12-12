/*===-- malloc.c - malloc/free/realloc over VirtualAlloc ----------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Self-contained allocator on VirtualAlloc arenas (HeapAlloc family
 * exists on the device too, @44-50; VirtualAlloc was chosen so large
 * allocations and arena growth share one mechanism and no process-heap
 * semantics are assumed). First-fit free list with boundary-tag
 * coalescing; allocations above the large threshold get a dedicated
 * VirtualAlloc region released on free.
 *
 * Block layout (sizes are multiples of 8, header 16 bytes):
 *   [size|flags][user_offset] ... user bytes ... [size|flags footer]
 * user_offset is the distance from block start to the user pointer
 * (16 normally, more for aligned_alloc); the word immediately before
 * the user pointer always holds it, so free() can find the block.
 *
 * Thread safety: one CRITICAL_SECTION, lazily initialised with an
 * InterlockedCompareExchange state machine (no INIT_ONCE on device).
 * malloc is callable before __wince_libc_init (crt0 builds argv first).
 *
 * Phase 1c: LLVM libc provides malloc entry points; this allocator
 * becomes its OS-layer backing or is replaced wholesale. Callers only
 * see the standard interface.
 *
 *===----------------------------------------------------------------------===*/

#include "libc_internal.h"

#include <stdlib.h>
#include <string.h>

#define ARENA_SIZE (256u * 1024u)
#define LARGE_THRESHOLD (64u * 1024u)
#define MIN_BLOCK 32u
#define FLAG_USED 1u
#define FLAG_LARGE 2u
#define SIZE_MASK (~(size_t)7u)

struct arena {
  struct arena *next;
  size_t size; /* total bytes including this header */
};

static struct arena *arenas;
static void *free_list; /* block starts, next ptr in first payload word */

static WINCE_CRITICAL_SECTION malloc_lock;
static volatile int32_t malloc_lock_state; /* 0=uninit 1=initing 2=ready */

static void lock(void) {
  if (malloc_lock_state != 2) {
    if (InterlockedCompareExchange(&malloc_lock_state, 1, 0) == 0) {
      InitializeCriticalSection(&malloc_lock);
      InterlockedExchange(&malloc_lock_state, 2);
    } else {
      while (malloc_lock_state != 2) {
        /* spin: initialisation is a few instructions, single winner */
      }
    }
  }
  EnterCriticalSection(&malloc_lock);
}

static void unlock(void) { LeaveCriticalSection(&malloc_lock); }

static size_t block_size(const void *block) {
  return *(const size_t *)block & SIZE_MASK;
}
static int block_used(const void *block) {
  return (*(const size_t *)block & FLAG_USED) != 0;
}
static void set_block(void *block, size_t size, size_t flags) {
  *(size_t *)block = size | flags;
  *(size_t *)((char *)block + size - sizeof(size_t)) = size | flags;
}

static size_t round8(size_t n) { return (n + 7u) & ~(size_t)7u; }

/* Bytes a block must span to serve `size` user bytes at `alignment`
 * (alignment <= 8 needs no padding beyond the header). */
static size_t needed(size_t size, size_t alignment) {
  size_t pad = alignment > 8 ? alignment : 0;
  return round8(16 + pad + size + sizeof(size_t));
}

static int grow_arena(size_t min_block) {
  size_t total = ARENA_SIZE;
  if (min_block + sizeof(struct arena) > total)
    total = round8(min_block + sizeof(struct arena));
  struct arena *a = (struct arena *)VirtualAlloc(
      NULL, total, WINCE_MEM_COMMIT | WINCE_MEM_RESERVE,
      WINCE_PAGE_READWRITE);
  if (a == NULL)
    return -1;
  a->next = arenas;
  a->size = total;
  arenas = a;
  char *block = (char *)a + sizeof(struct arena);
  size_t bsize = total - sizeof(struct arena);
  set_block(block, bsize, 0);
  *(void **)(block + 16) = free_list;
  free_list = block;
  return 0;
}

static void *alloc_locked(size_t size, size_t alignment) {
  if (size == 0)
    size = 1;
  size_t want = needed(size, alignment);

  if (want > LARGE_THRESHOLD && alignment <= 4096) {
    size_t total = round8(16 + (alignment > 8 ? alignment : 0) + size +
                          sizeof(size_t));
    char *block = (char *)VirtualAlloc(
        NULL, total, WINCE_MEM_COMMIT | WINCE_MEM_RESERVE,
        WINCE_PAGE_READWRITE);
    if (block == NULL)
      return NULL;
    set_block(block, total, FLAG_USED | FLAG_LARGE);
    uintptr_t user = (uintptr_t)block + 16;
    if (alignment > 8)
      user = (user + alignment - 1) & ~(uintptr_t)(alignment - 1);
    *(size_t *)(user - sizeof(size_t)) = (size_t)(user - (uintptr_t)block);
    return (void *)user;
  }

  for (int attempt = 0; attempt < 2; ++attempt) {
    void **link = &free_list;
    while (*link != NULL) {
      char *block = (char *)*link;
      size_t bsize = block_size(block);
      if (bsize >= want) {
        if (bsize - want >= MIN_BLOCK) {
          /* split: tail stays free, replaces this entry */
          char *tail = block + want;
          set_block(tail, bsize - want, 0);
          *(void **)(tail + 16) = *(void **)(block + 16);
          *link = tail;
          set_block(block, want, FLAG_USED);
        } else {
          *link = *(void **)(block + 16);
          set_block(block, bsize, FLAG_USED);
        }
        uintptr_t user = (uintptr_t)block + 16;
        if (alignment > 8)
          user = (user + alignment - 1) & ~(uintptr_t)(alignment - 1);
        *(size_t *)(user - sizeof(size_t)) =
            (size_t)(user - (uintptr_t)block);
        return (void *)user;
      }
      link = (void **)(block + 16);
    }
    if (grow_arena(want) != 0)
      return NULL;
  }
  return NULL;
}

static void free_locked(void *ptr) {
  if (ptr == NULL)
    return;
  size_t offset = *(size_t *)((char *)ptr - sizeof(size_t));
  char *block = (char *)ptr - offset;
  size_t flags = *(size_t *)block;
  size_t bsize = flags & SIZE_MASK;
  if (flags & FLAG_LARGE) {
    VirtualFree(block, 0, WINCE_MEM_RELEASE);
    return;
  }
  /* Coalesce with physical neighbours inside the same arena. Free-list
   * entries absorbed here become stale; they are recognised during
   * alloc because their header no longer describes a free block of
   * the recorded size... to keep that sound we instead unlink eagerly
   * below. Arena count is small, list scans are acceptable Phase 1b. */
  struct arena *owner = NULL;
  for (struct arena *a = arenas; a != NULL; a = a->next) {
    if (block >= (char *)a + sizeof(struct arena) &&
        block < (char *)a + a->size) {
      owner = a;
      break;
    }
  }
  char *start = block;
  size_t total = bsize;
  if (owner != NULL) {
    char *arena_end = (char *)owner + owner->size;
    char *next = block + bsize;
    if (next < arena_end && !block_used(next))
      total += block_size(next);
    if (block > (char *)owner + sizeof(struct arena)) {
      size_t prev_footer = *(size_t *)(block - sizeof(size_t));
      if ((prev_footer & FLAG_USED) == 0) {
        start = block - (prev_footer & SIZE_MASK);
        total += prev_footer & SIZE_MASK;
      }
    }
  }
  /* Unlink any free-list entries inside the merged range. */
  void **link = &free_list;
  while (*link != NULL) {
    char *entry = (char *)*link;
    if (entry >= start && entry < start + total)
      *link = *(void **)(entry + 16);
    else
      link = (void **)(entry + 16);
  }
  set_block(start, total, 0);
  *(void **)(start + 16) = free_list;
  free_list = start;
}

void *malloc(size_t size) {
  lock();
  void *p = alloc_locked(size, 8);
  unlock();
  if (p == NULL)
    errno = ENOMEM;
  return p;
}

void free(void *ptr) {
  if (ptr == NULL)
    return;
  lock();
  free_locked(ptr);
  unlock();
}

void *calloc(size_t nmemb, size_t size) {
  if (size != 0 && nmemb > (size_t)-1 / size) {
    errno = ENOMEM;
    return NULL;
  }
  size_t total = nmemb * size;
  void *p = malloc(total != 0 ? total : 1);
  if (p != NULL)
    memset(p, 0, total);
  return p;
}

void *realloc(void *ptr, size_t size) {
  if (ptr == NULL)
    return malloc(size);
  if (size == 0) {
    free(ptr);
    return NULL;
  }
  size_t offset = *(size_t *)((char *)ptr - sizeof(size_t));
  char *block = (char *)ptr - offset;
  size_t capacity = block_size(block) - offset - sizeof(size_t);
  if (size <= capacity)
    return ptr;
  void *fresh = malloc(size);
  if (fresh == NULL)
    return NULL;
  memcpy(fresh, ptr, capacity < size ? capacity : size);
  free(ptr);
  return fresh;
}

void *aligned_alloc(size_t alignment, size_t size) {
  if (alignment == 0 || (alignment & (alignment - 1)) != 0 ||
      alignment > 4096) {
    errno = EINVAL;
    return NULL;
  }
  lock();
  void *p = alloc_locked(size, alignment);
  unlock();
  if (p == NULL)
    errno = ENOMEM;
  return p;
}

int posix_memalign(void **memptr, size_t alignment, size_t size) {
  if (alignment < sizeof(void *) || (alignment & (alignment - 1)) != 0)
    return EINVAL;
  void *p = aligned_alloc(alignment, size);
  if (p == NULL)
    return ENOMEM;
  *memptr = p;
  return 0;
}
