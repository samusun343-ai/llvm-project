//===-- WinCE POSIX surface over the fd table -------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L3 (design/libc-migration.md): stat/dir/mmap/dlopen and the
// rest of the libc-min posix.c surface, as OS-layer wrappers the
// entrypoints under src/<header>/wince/ forward to.  Honest limits
// carry over from libc-min: no permission bits beyond the
// read-only attribute, no owners, no symlinks or hard links,
// directory enumeration is a snapshot, mmap is a VirtualAlloc copy
// with writeback on msync/munmap only.
//
// Wrappers return errno values; they never set libc_errno.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_POSIX_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_POSIX_H

#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/error_or.h"
#include "src/__support/macros/config.h"

#include <stddef.h>
#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {

// Internal stat result; the entrypoint copies it into the public
// struct stat (whose field order is upstream's, not libc-min's).
struct StatResult {
  uint64_t dev = 0;
  uint64_t ino = 0;
  uint32_t mode = 0; // S_IF* | permission bits (libc-min values)
  uint32_t nlink = 1;
  int64_t size = 0;
  int64_t atime_sec = 0;
  int32_t atime_nsec = 0;
  int64_t mtime_sec = 0;
  int32_t mtime_nsec = 0;
  int64_t ctime_sec = 0;
  int32_t ctime_nsec = 0;
  // Birth (creation) time: the filesystem records it
  // (creation_time); statx exposes it as stx_btime.  ctime
  // above is a different meaning (status change) and reports
  // max(mtime, creation) -- see fill_stat in posix.cpp for the
  // policy and its stated limit.  has_btime is false when the
  // filesystem recorded no creation time.
  int64_t btime_sec = 0;
  int32_t btime_nsec = 0;
  bool has_btime = false;
};

int stat_at(int dirfd, const char *path, StatResult *out);
// follow=false is lstat: a symlink marker reports S_IFLNK.
int stat_at_flags(int dirfd, const char *path, StatResult *out, bool follow);
int stat_fd(int fd, StatResult *out);
int mkdir_at(int dirfd, const char *path);
int rmdir_path(const char *path);
int chmod_at(int dirfd, const char *path, uint32_t mode);
int chmod_fd(int fd, uint32_t mode);
int truncate_path(const char *path, int64_t length);
int truncate_fd(int fd, int64_t length);
int fsync_fd(int fd);

// Directory snapshot.  Entries are heap-owned by the stream.
struct DirEntry {
  uint64_t ino = 0;
  uint8_t type = 0; // DT_* values
  char name[256];
};
struct DirStream {
  int fd = -1;     // owned directory fd, or -1
  char *path = nullptr; // resolved directory path (rewinddir)
  DirEntry *entries = nullptr;
  size_t count = 0;
  size_t cap = 0;
  size_t pos = 0;
};
ErrorOr<DirStream *> dir_open(const char *path);
ErrorOr<DirStream *> dir_open_fd(int fd);
const DirEntry *dir_read(DirStream *dir); // nullptr at EOF
int dir_close(DirStream *dir);
void dir_rewind(DirStream *dir);
// seekdir/telldir over the snapshot position.
void dir_seek(DirStream *dir, long pos);
long dir_tell(const DirStream *dir);

// Times: each entry is {sec, nsec}; nsec may be UTIME_NOW/OMIT
// values ((1<<30)-1 / (1<<30)-2).  A null times pointer means now.
struct TimeSpecPair {
  int64_t sec;
  int32_t nsec;
};
int utimens_at(int dirfd, const char *path, const TimeSpecPair *times);
int utimens_fd(int fd, const TimeSpecPair *times);

struct StatvfsResult {
  uint64_t blocks = 0;
  uint64_t bfree = 0;
  uint64_t bavail = 0;
};
int statvfs_path(const char *path, StatvfsResult *out);
int statvfs_fd(int fd, StatvfsResult *out);

// realpath: caller frees the result with heap_free.
ErrorOr<char *> realpath_resolved(const char *path);

// mmap approximation (see header comment).  prot/flags are the
// public PROT_*/MAP_* values from wince/sys-mman-macros.h.
ErrorOr<void *> mmap_impl(void *addr, size_t length, int prot, int flags,
                          int fd, int64_t offset);
int munmap_impl(void *addr, size_t length);
int mprotect_impl(void *addr, size_t length, int prot);
int msync_impl(void *addr, size_t length);

// dlopen over LoadLibraryW/GetProcAddress.  A "#<ordinal>" dlsym
// name resolves by ordinal.  dl_error returns the pending message
// (clearing it) or nullptr.
ErrorOr<void *> dl_open(const char *filename);
ErrorOr<void *> dl_sym(void *handle, const char *symbol);
int dl_close(void *handle);
char *dl_error();

// dladdr backing: module base from VirtualQuery, nearest export
// from the in-memory PE export directory, module path from
// GetModuleFileNameW.  Strings live in thread-local storage.
// Returns 0 on success, an errno value when the address is not
// in a module image.
struct DlAddrResult {
  const char *fname = nullptr; // '/'-separated module path
  void *fbase = nullptr;
  const char *sname = nullptr; // nearest named export, or nullptr
  void *saddr = nullptr;       // its address, or nullptr
};
int dl_addr(const void *addr, DlAddrResult *out);

// Device CSPRNG bytes (rand_s); 0 or an errno value.
int get_entropy(void *buf, size_t len);

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_POSIX_H
