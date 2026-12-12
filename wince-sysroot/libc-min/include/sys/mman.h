/*===-- sys/mman.h - WinCE minimal libc (Phase 2c) ----------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * mmap is a VirtualAlloc approximation (src/posix.c), NOT a real
 * file mapping.  Limits, stated plainly:
 *  - MAP_SHARED file mappings are a private copy of the file bytes;
 *    writes reach the file only on msync/munmap, are not visible to
 *    other mappings or processes before that, and writeback covers
 *    at most the file size observed at mmap time.
 *  - MAP_PRIVATE never writes back.
 *  - The mapping length is rounded up to whole pages; bytes past the
 *    file size read as zero instead of raising SIGBUS.
 *  - PROT_EXEC maps PAGE_EXECUTE_READWRITE (WinCE has no separate
 *    execute-read guarantee we rely on).
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_SYS_MMAN_H
#define _WINCE_LIBCMIN_SYS_MMAN_H

#include <stddef.h>
#include <sys/types.h>

#define PROT_NONE 0x0
#define PROT_READ 0x1
#define PROT_WRITE 0x2
#define PROT_EXEC 0x4

#define MAP_SHARED 0x01
#define MAP_PRIVATE 0x02
#define MAP_FIXED 0x10
#define MAP_ANONYMOUS 0x20
#define MAP_ANON MAP_ANONYMOUS
#define MAP_NORESERVE 0x4000
#define MAP_FAILED ((void *)-1)

#define MS_ASYNC 1
#define MS_INVALIDATE 2
#define MS_SYNC 4

#define MADV_NORMAL 0
#define MADV_RANDOM 1
#define MADV_SEQUENTIAL 2
#define MADV_WILLNEED 3
#define MADV_DONTNEED 4

#ifdef __cplusplus
extern "C" {
#endif

void *mmap(void *addr, size_t length, int prot, int flags, int fd,
           off_t offset);
int munmap(void *addr, size_t length);
int mprotect(void *addr, size_t length, int prot);
int msync(void *addr, size_t length, int flags);
int madvise(void *addr, size_t length, int advice);

#ifdef __cplusplus
}
#endif
#endif
