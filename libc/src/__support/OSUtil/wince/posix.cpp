//===-- WinCE POSIX surface over the fd table -------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Ported from libc-min/src/posix.c (stage L3; see posix.h).
// Device entry points (ordinals in api.h): CreateDirectoryW @160,
// FindFirstFileW @167, SetFileAttributesW @169,
// GetFileInformationByHandle @174, GetFileTime @176,
// SetFileTime @177, SetEndOfFile @178, FindClose @180,
// FindNextFileW @181, GetDiskFreeSpaceExW @184, VirtualProtect
// @526, LoadLibraryW @528, FreeLibrary @529, GetProcAddressW
// @530, GetProcAddressA @1230, GetModuleHandleW @1177, rand_s
// @2655 -- all confirmed against the generated coredll.def
// (ordinal numbers only).
//
//===----------------------------------------------------------------------===//

#include "src/__support/OSUtil/wince/posix.h"

#include "hdr/types/struct_stat.h"
#include "src/__support/OSUtil/wince/complete.h"
#include "src/__support/OSUtil/wince/contracts.h"
#include "src/__support/libc_errno.h"
// io_uring/perf ring mmap hook (posix2_bpf_uring.cpp): mmap of a
// ring fd at IORING_OFF_* returns the ring memory itself.
extern "C" __attribute__((weak)) void *__wince_posix2_mmap_ext(
    int fd, int64_t offset, size_t length);

#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/errno.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/OSUtil/wince/partial_link.h"
#include "src/__support/macros/config.h"
#include "src/__support/time/wince/clock_impl.h"
#include "src/string/memory_utils/inline_memcpy.h"

#include <stddef.h>
#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace {

size_t str_len(const char *s) {
  size_t n = 0;
  while (s[n] != '\0')
    ++n;
  return n;
}
bool str_eq(const char *a, const char *b) {
  size_t i = 0;
  while (a[i] != '\0' && a[i] == b[i])
    ++i;
  return a[i] == b[i];
}
char *str_dup(const char *s) {
  size_t n = str_len(s);
  auto *out = static_cast<char *>(heap_alloc(n + 1));
  if (out != nullptr)
    inline_memcpy(out, s, n + 1);
  return out;
}

// S_IF* values (public sys/stat.h macros, libc-min identical).
[[maybe_unused]] constexpr uint32_t S_IFDIR_V = 0040000;
[[maybe_unused]] constexpr uint32_t S_IFREG_V = 0100000;
[[maybe_unused]] constexpr uint32_t S_IFCHR_V = 0020000;
[[maybe_unused]] constexpr uint32_t S_IFIFO_V = 0010000;
[[maybe_unused]] constexpr uint32_t S_IFSOCK_V = 0140000;

// FILETIME (100ns since 1601) <-> unix timespec parts.
[[maybe_unused]] constexpr int64_t FILETIME_EPOCH_OFFSET_100NS = 116444736000000000LL;

void filetime_to_parts(WINCE_FILETIME ft, int64_t *sec, int32_t *nsec) {
  int64_t v = (static_cast<int64_t>(ft.high) << 32) | ft.low;
  if (v == 0) { // unset on the device: report the epoch, not 1601
    *sec = 0;
    *nsec = 0;
    return;
  }
  int64_t unix100 = v - FILETIME_EPOCH_OFFSET_100NS;
  int64_t s = unix100 / 10000000LL;
  int64_t rem = unix100 % 10000000LL;
  if (rem < 0) {
    rem += 10000000LL;
    --s;
  }
  *sec = s;
  *nsec = static_cast<int32_t>(rem * 100);
}

WINCE_FILETIME parts_to_filetime(int64_t sec, int32_t nsec) {
  int64_t v = sec * 10000000LL + nsec / 100 + FILETIME_EPOCH_OFFSET_100NS;
  WINCE_FILETIME ft;
  ft.low = static_cast<DWORD>(static_cast<uint64_t>(v));
  ft.high = static_cast<DWORD>(static_cast<uint64_t>(v) >> 32);
  return ft;
}

uint32_t mode_from_attrs(DWORD attrs) {
  if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0)
    return S_IFDIR_V | 0755;
  if ((attrs & FILE_ATTRIBUTE_READONLY) != 0)
    return S_IFREG_V | 0444;
  return S_IFREG_V | 0644;
}

// Timestamp policy.  The filesystem records creation, access
// and write times; there is no inode-status-change time.
//   btime (statx stx_btime, Metadata::created): the recorded
//     creation time, exposed as itself.  Unrecorded (FILETIME
//     0) means has_btime is false and statx clears the mask bit
//     instead of inventing a value.
//   ctim (st_ctim, statx stx_ctime): POSIX status-change time.
//     Creation time is a different meaning and is not reported
//     under this name.  The reported value is
//     max(mtime, creation): every write changes both mtime and
//     ctime on POSIX, and creation is the first status change,
//     so this is the latest status-affecting change the
//     filesystem actually recorded -- a lower bound on the true
//     ctime.  Metadata-only changes (chmod/rename/link count)
//     after the last write are not reflected; that is the
//     stated Partial limit, not a silent substitution.
//   atim/mtim: the recorded values; FILETIME 0 reports the
//     epoch (unrecorded), as before.
void fill_stat(StatResult *out, DWORD attrs, WINCE_FILETIME atime,
               WINCE_FILETIME mtime, WINCE_FILETIME creation, uint64_t size,
               uint64_t dev, uint64_t ino, uint32_t nlink) {
  *out = StatResult{};
  out->dev = dev;
  out->ino = ino;
  out->mode = mode_from_attrs(attrs);
  out->nlink = nlink != 0 ? nlink : 1;
  out->size = static_cast<int64_t>(size);
  filetime_to_parts(atime, &out->atime_sec, &out->atime_nsec);
  filetime_to_parts(mtime, &out->mtime_sec, &out->mtime_nsec);
  filetime_to_parts(creation, &out->btime_sec, &out->btime_nsec);
  out->has_btime = creation.low != 0 || creation.high != 0;
  if (out->mtime_sec > out->btime_sec ||
      (out->mtime_sec == out->btime_sec &&
       out->mtime_nsec >= out->btime_nsec)) {
    out->ctime_sec = out->mtime_sec;
    out->ctime_nsec = out->mtime_nsec;
  } else {
    out->ctime_sec = out->btime_sec;
    out->ctime_nsec = out->btime_nsec;
  }
}

int stat_resolved_inner(const char *resolved, StatResult *out) {
  static const char *const dev_names[] = {
      "/dev/null", "/dev/zero", "/dev/full", "/dev/urandom",
      "/dev/random", "/dev/tty", "/dev/stdin", "/dev/stdout",
      "/dev/stderr", "/proc/self/exe"};
  for (size_t i = 0; i < sizeof(dev_names) / sizeof(dev_names[0]); ++i) {
    if (!is_special_path(resolved, dev_names[i]))
      continue;
    // Synthesised character devices (see fd.cpp open_resolved).
    *out = StatResult{};
    out->mode = S_IFCHR_V | 0666;
    out->nlink = 1;
    out->ino = static_cast<uint64_t>(2 + i);
    return 0;
  }
  if (is_special_path(resolved, "/dev") ||
      is_special_path(resolved, "/proc") ||
      is_special_path(resolved, "/proc/self") ||
      is_special_path(resolved, "/dev/fd") ||
      is_special_path(resolved, "/proc/self/fd")) {
    *out = StatResult{};
    out->mode = S_IFDIR_V | 0555;
    out->nlink = 1;
    out->ino = 1;
    return 0;
  }
  if (str_eq(resolved, "/")) {
    WINCE_FILETIME zero{0, 0};
    fill_stat(out, FILE_ATTRIBUTE_DIRECTORY, zero, zero, zero, 0, 0, 1, 1);
    return 0;
  }
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return error;
  DWORD attrs = ::GetFileAttributesW(wide);
  if (attrs == INVALID_FILE_ATTRIBUTES) {
    int rc = last_errno();
    heap_free(wide);
    return rc;
  }
  if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
    HANDLE h = ::CreateFileW(wide, GENERIC_READ, FILE_SHARE_RW, nullptr,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      BY_HANDLE_FILE_INFORMATION info;
      BOOL ok = ::GetFileInformationByHandle(h, &info);
      ::CloseHandle(h);
      if (ok) {
        uint64_t size =
            (static_cast<uint64_t>(info.file_size_high) << 32) |
            info.file_size_low;
        uint64_t ino =
            (static_cast<uint64_t>(info.file_index_high) << 32) |
            info.file_index_low;
        fill_stat(out, info.file_attributes, info.last_access_time,
                  info.last_write_time, info.creation_time, size,
                  info.volume_serial_number, ino, info.number_of_links);
        heap_free(wide);
        return 0;
      }
    }
  }
  // Directory (or a file we could not open): FindFirstFileW on the
  // exact path.  A path containing '*' or '?' is read as a pattern
  // by the OS; there is no escape, so such names can stat the
  // wrong entry -- documented, not hidden.
  FIND_DATA data;
  HANDLE find = ::FindFirstFileW(wide, &data);
  heap_free(wide);
  if (find == INVALID_HANDLE_VALUE) {
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
      WINCE_FILETIME zero{0, 0};
      fill_stat(out, attrs, zero, zero, zero, 0, 0, 0, 1);
      return 0;
    }
    return last_errno();
  }
  ::FindClose(find);
  uint64_t size =
      (static_cast<uint64_t>(data.file_size_high) << 32) | data.file_size_low;
  fill_stat(out, data.file_attributes, data.last_access_time,
            data.last_write_time, data.creation_time,
            (data.file_attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? 0 : size,
            0, 0, 1);
  return 0;
}

int stat_resolved_follow(const char *resolved, StatResult *out, bool follow,
                         int depth) {
  int rc = stat_resolved_inner(resolved, out);
  if (rc != 0)
    return rc;
  int marker = marker_kind(resolved);
  if (marker == 1) {
    out->mode = S_IFIFO_V | 0666;
    out->size = 0;
  } else if (marker == 2) {
    out->mode = S_IFSOCK_V | 0777;
    out->size = 0;
  } else if (marker == 3 && !follow) {
    out->mode = 0120000 | 0777; // S_IFLNK
    out->nlink = 1;
    char target[1024];
    if (link_read_resolved(resolved, target, sizeof(target)) == 3)
      out->size = static_cast<int64_t>(str_len(target));
  } else if (marker == 0) {
    uint32_t nlink = partial_link_nlink(resolved);
    if (nlink != 0)
      out->nlink = nlink;
  } else if ((marker == 3 || marker == 4) && depth < 8) {
    char target[1024];
    if (link_read_resolved(resolved, target, sizeof(target)) != 0) {
      int error = 0;
      char *next = link_target_resolved(resolved, target, &error);
      if (next == nullptr)
        return error;
      rc = stat_resolved_follow(next, out, follow, depth + 1);
      heap_free(next);
      return rc;
    }
  }
  return 0;
}

int stat_resolved(const char *resolved, StatResult *out) {
  return stat_resolved_follow(resolved, out, true, 0);
}

int mkdir_resolved(const char *resolved) {
  if (str_eq(resolved, "/"))
    return EEXIST;
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return error;
  BOOL ok = ::CreateDirectoryW(wide, nullptr);
  int rc = ok ? 0 : last_errno();
  heap_free(wide);
  return rc;
}

int rmdir_resolved(const char *resolved) {
  if (str_eq(resolved, "/"))
    return EBUSY;
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return error;
  DWORD attrs = ::GetFileAttributesW(wide);
  if (attrs == INVALID_FILE_ATTRIBUTES) {
    int rc = last_errno();
    heap_free(wide);
    return rc;
  }
  if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
    heap_free(wide);
    return ENOTDIR;
  }
  static const DWORD backoff_ms[] = {5, 10, 20, 40, 80, 160, 320, 640};
  int rc = EIO;
  for (size_t i = 0;; ++i) {
    if (::RemoveDirectoryW(wide)) {
      rc = 0;
      break;
    }
    DWORD err = ::GetLastError();
    if ((err != ERROR_SHARING_VIOLATION && err != ERROR_LOCK_VIOLATION) ||
        i >= sizeof(backoff_ms) / sizeof(backoff_ms[0])) {
      rc = errno_from_win32(err);
      break;
    }
    ::Sleep(backoff_ms[i]);
  }
  heap_free(wide);
  return rc;
}

int chmod_resolved(const char *resolved, uint32_t mode) {
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return error;
  DWORD attrs = ::GetFileAttributesW(wide);
  if (attrs == INVALID_FILE_ATTRIBUTES) {
    int rc = last_errno();
    heap_free(wide);
    return rc;
  }
  DWORD next = attrs;
  if ((mode & 0222) != 0)
    next &= ~FILE_ATTRIBUTE_READONLY;
  else
    next |= FILE_ATTRIBUTE_READONLY;
  if (next == attrs) {
    heap_free(wide);
    return 0;
  }
  BOOL ok = ::SetFileAttributesW(wide, next);
  int rc = ok ? 0 : last_errno();
  heap_free(wide);
  return rc;
}

} // namespace

int stat_at(int dirfd, const char *path, StatResult *out) {
  return stat_at_flags(dirfd, path, out, true);
}

int stat_at_flags(int dirfd, const char *path, StatResult *out, bool follow) {
  int error = 0;
  char *resolved = resolve_at(dirfd, path, &error);
  if (resolved == nullptr)
    return error;
  int rc = stat_resolved_follow(resolved, out, follow, 0);
  heap_free(resolved);
  return rc;
}

int stat_fd(int fd, StatResult *out) {
  if (!fd_is_open(fd))
    return EBADF;
  if (fd_kind(fd) == FdKind::FILE) {
    BY_HANDLE_FILE_INFORMATION info;
    if (::GetFileInformationByHandle(fd_handle(fd), &info)) {
      uint64_t size = (static_cast<uint64_t>(info.file_size_high) << 32) |
                      info.file_size_low;
      uint64_t ino = (static_cast<uint64_t>(info.file_index_high) << 32) |
                     info.file_index_low;
      fill_stat(out, info.file_attributes, info.last_access_time,
                info.last_write_time, info.creation_time, size,
                info.volume_serial_number, ino, info.number_of_links);
      return 0;
    }
  }
  const char *path = fd_path(fd);
  if (path != nullptr && fd_kind(fd) == FdKind::FILE) {
    int rc = stat_resolved(path, out);
    uint32_t nlink = partial_link_nlink(path);
    if (rc == 0 && nlink != 0)
      out->nlink = nlink;
    return rc;
  }
  if (path != nullptr && fd_kind(fd) == FdKind::DIR)
    return stat_resolved(path, out);
  // Sockets, extension fds and stdio endpoints: synthesised
  // types (S_IFSOCK for sockets, S_IFCHR otherwise), size 0.
  WINCE_FILETIME zero{0, 0};
  fill_stat(out, 0, zero, zero, zero, 0, 0, 0, 1);
  out->mode = (fd_kind(fd) == FdKind::SOCKET
                   ? S_IFSOCK_V
                   : fd_kind(fd) == FdKind::PIPE_FILE ? S_IFIFO_V
                                                      : S_IFCHR_V) |
              0620;
  out->ino = static_cast<uint64_t>(fd + 16);
  return 0;
}

int mkdir_at(int dirfd, const char *path) {
  int error = 0;
  char *resolved = resolve_at(dirfd, path, &error);
  if (resolved == nullptr)
    return error;
  int rc = mkdir_resolved(resolved);
  heap_free(resolved);
  return rc;
}

int rmdir_path(const char *path) {
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return error;
  int rc = rmdir_resolved(resolved);
  heap_free(resolved);
  return rc;
}

int chmod_at(int dirfd, const char *path, uint32_t mode) {
  int error = 0;
  char *resolved = resolve_at(dirfd, path, &error);
  if (resolved == nullptr)
    return error;
  int rc = chmod_resolved(resolved, mode);
  heap_free(resolved);
  return rc;
}

int chmod_fd(int fd, uint32_t mode) {
  const char *path = fd_path(fd);
  if (path == nullptr)
    return fd_is_open(fd) ? EINVAL : EBADF;
  return chmod_resolved(path, mode);
}

int truncate_fd(int fd, int64_t length) {
  if (length < 0)
    return EINVAL;
  HANDLE h = fd_handle(fd);
  if (h == nullptr)
    return fd_is_open(fd) ? EINVAL : EBADF;
  // Preserve the file offset, as POSIX requires.
  int32_t cur_high = 0;
  DWORD cur_low = ::SetFilePointer(h, 0, &cur_high, FILE_CURRENT);
  int32_t high = static_cast<int32_t>(length >> 32);
  DWORD low = ::SetFilePointer(
      h, static_cast<int32_t>(length & 0xffffffff), &high, FILE_BEGIN);
  if (low == INVALID_SET_FILE_POINTER && ::GetLastError() != 0)
    return last_errno();
  BOOL ok = ::SetEndOfFile(h);
  DWORD saved = ok ? 0 : ::GetLastError();
  ::SetFilePointer(h, static_cast<int32_t>(cur_low), &cur_high, FILE_BEGIN);
  if (!ok)
    return errno_from_win32(saved);
  return 0;
}

int truncate_path(const char *path, int64_t length) {
  if (length < 0)
    return EINVAL;
  auto fd = fd_open_flags(AT_FDCWD_VALUE, path, O_WRONLY_V);
  if (!fd.has_value())
    return fd.error();
  int rc = truncate_fd(fd.value(), length);
  fd_close(fd.value());
  return rc;
}

int fsync_fd(int fd) {
  HANDLE h = fd_handle(fd);
  if (h == nullptr) {
    if (fd_kind(fd) == FdKind::DIR)
      return 0; // nothing buffered for a path-backed directory
    return fd_is_open(fd) ? EINVAL : EBADF;
  }
  return ::FlushFileBuffers(h) ? 0 : last_errno();
}

namespace {

int dir_snapshot(DirStream *dir) {
  dir->count = 0;
  dir->pos = 0;
  char pattern[MAX_PATH_UTF8];
  size_t plen = str_len(dir->path);
  if (plen + 3 > sizeof(pattern))
    return ENAMETOOLONG;
  inline_memcpy(pattern, dir->path, plen);
  if (plen == 1 && pattern[0] == '/')
    inline_memcpy(pattern + plen, "*", 2);
  else
    inline_memcpy(pattern + plen, "/*", 3);

  int error = 0;
  WCHAR *wide = resolved_to_utf16(pattern, &error);
  if (wide == nullptr)
    return error;
  FIND_DATA data;
  HANDLE find = ::FindFirstFileW(wide, &data);
  heap_free(wide);
  if (find == INVALID_HANDLE_VALUE) {
    DWORD err = ::GetLastError();
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_NO_MORE_FILES)
      return 0; // empty directory
    return errno_from_win32(err);
  }
  for (;;) {
    data.file_name[259] = 0;
    char name[768];
    __wince_utf16_to_utf8(name, sizeof(name), data.file_name);
    if (!str_eq(name, ".") && !str_eq(name, "..") && name[0] != '\0' &&
        !partial_link_is_sidecar(name)) {
      if (dir->count == dir->cap) {
        size_t ncap = dir->cap != 0 ? dir->cap * 2 : 16;
        auto *fresh = static_cast<DirEntry *>(
            heap_realloc(dir->entries, ncap * sizeof(DirEntry)));
        if (fresh == nullptr) {
          ::FindClose(find);
          return ENOMEM;
        }
        dir->entries = fresh;
        dir->cap = ncap;
      }
      DirEntry &e = dir->entries[dir->count++];
      e = DirEntry{};
      e.type = (data.file_attributes & FILE_ATTRIBUTE_DIRECTORY) != 0
                   ? 4  // DT_DIR
                   : 8; // DT_REG
      size_t nlen = str_len(name);
      if (nlen >= sizeof(e.name))
        nlen = sizeof(e.name) - 1;
      inline_memcpy(e.name, name, nlen);
      e.name[nlen] = '\0';
    }
    if (!::FindNextFileW(find, &data))
      break;
  }
  ::FindClose(find);
  return 0;
}

ErrorOr<DirStream *> dir_from_resolved(char *resolved, int owned_fd) {
  StatResult st;
  int rc = stat_resolved(resolved, &st);
  if (rc != 0)
    return Error(rc);
  if ((st.mode & 0170000) != S_IFDIR_V)
    return Error(ENOTDIR);
  auto *dir = static_cast<DirStream *>(heap_alloc(sizeof(DirStream)));
  if (dir == nullptr)
    return Error(ENOMEM);
  *dir = DirStream{};
  dir->fd = owned_fd;
  dir->path = resolved;
  rc = dir_snapshot(dir);
  if (rc != 0) {
    heap_free(dir->entries);
    heap_free(dir);
    return Error(rc);
  }
  return dir;
}

} // namespace

ErrorOr<DirStream *> dir_open(const char *path) {
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return Error(error);
  auto fd = open_dir_fd(resolved);
  if (!fd.has_value()) {
    heap_free(resolved);
    return Error(fd.error());
  }
  auto dir = dir_from_resolved(resolved, fd.value());
  if (!dir.has_value()) {
    fd_close(fd.value());
    heap_free(resolved);
  }
  return dir;
}

ErrorOr<DirStream *> dir_open_fd(int fd) {
  char *resolved = nullptr;
  int rc = detach_dir_fd(fd, &resolved);
  if (rc != 0)
    return Error(rc);
  auto dir = dir_from_resolved(resolved, -1);
  if (!dir.has_value()) {
    heap_free(resolved);
    return dir;
  }
  // Keep a directory fd so dirfd() works and closedir closes it,
  // matching the POSIX ownership contract.
  auto new_fd = open_dir_fd(dir.value()->path);
  dir.value()->fd = new_fd.has_value() ? new_fd.value() : -1;
  return dir;
}

const DirEntry *dir_read(DirStream *dir) {
  if (dir == nullptr || dir->pos >= dir->count)
    return nullptr; // EOF: errno untouched, per POSIX
  return &dir->entries[dir->pos++];
}

int dir_close(DirStream *dir) {
  if (dir == nullptr)
    return EBADF;
  if (dir->fd >= 0)
    fd_close(dir->fd);
  heap_free(dir->entries);
  heap_free(dir->path);
  heap_free(dir);
  return 0;
}

void dir_rewind(DirStream *dir) {
  if (dir != nullptr)
    dir_snapshot(dir);
}

void dir_seek(DirStream *dir, long pos) {
  if (dir == nullptr)
    return;
  if (pos < 0)
    pos = 0;
  dir->pos = static_cast<size_t>(pos) <= dir->count
                 ? static_cast<size_t>(pos)
                 : dir->count;
}

long dir_tell(const DirStream *dir) {
  return dir == nullptr ? -1 : static_cast<long>(dir->pos);
}

// --- dladdr ----------------------------------------------------------
// Module base via VirtualQuery's allocation base, then the PE
// export directory in memory.  This is what makes backtrace
// symbolisation possible: the nearest named export at or below
// the address.  All reads are bounds-checked against SizeOfImage
// and the committed-region check, because a wild address must
// fail cleanly, not fault.

namespace {

thread_local char dl_addr_fname[1024];
thread_local char dl_addr_sname[512];

uint16_t read_u16(const unsigned char *p) {
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}
uint32_t read_u32(const unsigned char *p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

} // namespace

int dl_addr(const void *addr, DlAddrResult *out) {
  if (addr == nullptr || out == nullptr)
    return EINVAL;
  *out = DlAddrResult{};
  MEMORY_BASIC_INFORMATION info;
  const unsigned char *base = nullptr;
  if (::VirtualQuery(addr, &info, sizeof(info)) != 0 &&
      info.allocation_base != nullptr)
    base = static_cast<const unsigned char *>(info.allocation_base);
  // WinCE allocation_base is the process slot base, not always the
  // image base; fall back to the main module handle when the MZ
  // signature is not there (measured: dladdr(&main) failed).
  if (base == nullptr || !buffer_accessible(base, 64, false) ||
      base[0] != 'M' || base[1] != 'Z') {
    void *module = ::GetModuleHandleW(nullptr);
    base = static_cast<const unsigned char *>(module);
    if (base == nullptr || !buffer_accessible(base, 64, false) ||
        base[0] != 'M' || base[1] != 'Z') {
      // Last resort: scan down from the address at 64KiB steps
      // for an MZ/PE image whose SizeOfImage covers the address
      // (WinCE slot bases are not image bases).
      base = nullptr;
      uintptr_t start = reinterpret_cast<uintptr_t>(addr) & ~uintptr_t(0xffff);
      for (int i = 0; i < 512 && start >= 0x10000; ++i, start -= 0x10000) {
        const auto *cand = reinterpret_cast<const unsigned char *>(start);
        if (!buffer_accessible(cand, 64, false) || cand[0] != 'M' ||
            cand[1] != 'Z')
          continue;
        uint32_t off = read_u32(cand + 0x3c);
        if (off > 0x100000 || !buffer_accessible(cand + off, 24 + 96, false))
          continue;
        const unsigned char *pe_c = cand + off;
        if (pe_c[0] != 'P' || pe_c[1] != 'E' || read_u16(pe_c + 24) != 0x10b)
          continue;
        uint32_t size = read_u32(pe_c + 24 + 56);
        if (size != 0 &&
            reinterpret_cast<uintptr_t>(addr) - start < size) {
          base = cand;
          break;
        }
      }
      if (base == nullptr) {
        // Headers are not mapped at the slot base on this device
        // (measured: main at 0x11000, no MZ at 0x10000).  Fall
        // back to parsing the main module file: fname from
        // GetModuleFileNameW, sname from the file export table.
        // fbase is NOT the 64KiB slot base: allocation_base is a
        // slot-chunk base (measured 2026-12-16: exe text spans
        // slots 0x10000..0x70000), so the image base is found by
        // scanning down in 64KiB steps and verifying the .text
        // bytes against the file.  Main module only; other
        // modules still need the in-memory path above.
        WCHAR wide[512];
        DWORD got = ::GetModuleFileNameW(nullptr, wide, 512);
        if (got == 0 || got >= 512)
          return ENOENT;
        uintptr_t slot = reinterpret_cast<uintptr_t>(addr) & ~uintptr_t(0xffff);
        if (slot == 0)
          return ENOENT;
        __wince_utf16_to_utf8(dl_addr_fname, sizeof(dl_addr_fname), wide);
        for (char *q = dl_addr_fname; *q != '\0'; ++q)
          if (*q == '\\')
            *q = '/';
        out->fname = dl_addr_fname;
        out->fbase = reinterpret_cast<void *>(slot);
        HANDLE h = ::CreateFileW(wide, GENERIC_READ, FILE_SHARE_RW,
                                 nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
          constexpr DWORD CAP = 4u * 1024u * 1024u;
          auto *img = static_cast<unsigned char *>(heap_alloc(CAP));
          DWORD read_got = 0;
          if (img != nullptr &&
              ::ReadFile(h, img, CAP, &read_got, nullptr) &&
              read_got > 0x40 && img[0] == 'M' && img[1] == 'Z') {
            uint32_t pe_off = read_u32(img + 0x3c);
            if (pe_off + 24 + 96 <= read_got && img[pe_off] == 'P' &&
                img[pe_off + 1] == 'E') {
              const unsigned char *opt = img + pe_off + 24;
              uint32_t num_dirs = read_u32(opt + 92);
              uint32_t export_rva = num_dirs > 0 ? read_u32(opt + 96) : 0;
              uint16_t num_sec = read_u16(img + pe_off + 6);
              uint16_t opt_size = read_u16(img + pe_off + 20);
              const unsigned char *sec = opt + opt_size;
              auto rva_off = [&](uint32_t rva) -> int64_t {
                for (uint16_t i = 0; i < num_sec; ++i) {
                  const unsigned char *sh = sec + i * 40;
                  if (sh + 40 > img + read_got)
                    break;
                  uint32_t vsize = read_u32(sh + 8);
                  uint32_t va = read_u32(sh + 12);
                  uint32_t raw = read_u32(sh + 20);
                  if (rva >= va && rva < va + vsize)
                    return static_cast<int64_t>(raw + (rva - va));
                }
                return rva < read_got ? static_cast<int64_t>(rva) : -1;
              };
              // Recover the true image base (see above): scan
              // down from the slot base, verifying .text bytes.
              uintptr_t image_base = slot;
              {
                uint32_t size_of_image = read_u32(opt + 56);
                uint32_t text_va = 0, text_vsize = 0, text_raw = 0;
                for (uint16_t i = 0; i < num_sec; ++i) {
                  const unsigned char *sh = sec + i * 40;
                  if (sh + 40 > img + read_got)
                    break;
                  if (sh[0] == '.' && sh[1] == 't' && sh[2] == 'e' &&
                      sh[3] == 'x' && sh[4] == 't' && sh[5] == 0) {
                    text_vsize = read_u32(sh + 8);
                    text_va = read_u32(sh + 12);
                    text_raw = read_u32(sh + 20);
                  }
                }
                uintptr_t addr_v = reinterpret_cast<uintptr_t>(addr);
                if (text_va != 0 && text_raw + 16 <= read_got &&
                    size_of_image != 0) {
                  for (uintptr_t cand = slot; cand >= 0x10000;
                       cand -= 0x10000) {
                    if (addr_v < cand || addr_v - cand >= size_of_image)
                      break;
                    uintptr_t off = addr_v - cand;
                    if (off < text_va || off - text_va >= text_vsize)
                      continue;
                    const unsigned char *mem =
                        reinterpret_cast<const unsigned char *>(
                            cand + text_va);
                    MEMORY_BASIC_INFORMATION minfo;
                    if (::VirtualQuery(mem, &minfo, sizeof(minfo)) == 0 ||
                        minfo.type != 0x1000000u /* MEM_IMAGE */)
                      continue;
                    bool matched = true;
                    for (int i = 0; i < 16; ++i)
                      if (mem[i] != img[text_raw + i])
                        matched = false;
                    if (matched) {
                      image_base = cand;
                      break;
                    }
                  }
                }
              }
              out->fbase = reinterpret_cast<void *>(image_base);
              int64_t exp_off = export_rva != 0 ? rva_off(export_rva) : -1;
              if (exp_off >= 0 && exp_off + 40 <= read_got) {
                const unsigned char *exp = img + exp_off;
                uint32_t num_funcs = read_u32(exp + 20);
                uint32_t num_names = read_u32(exp + 24);
                uint32_t funcs_rva = read_u32(exp + 28);
                uint32_t names_rva = read_u32(exp + 32);
                uint32_t ords_rva = read_u32(exp + 36);
                uint32_t target_rva = static_cast<uint32_t>(
                    reinterpret_cast<uintptr_t>(addr) - image_base);
                uint32_t best = 0;
                int32_t best_idx = -1;
                int64_t funcs_off = rva_off(funcs_rva);
                if (funcs_off >= 0 && num_funcs <= 65536) {
                  for (uint32_t i = 0; i < num_funcs; ++i) {
                    int64_t o = funcs_off + i * 4;
                    if (o + 4 > read_got)
                      break;
                    uint32_t rva = read_u32(img + o);
                    if (rva != 0 && rva <= target_rva && rva >= best) {
                      best = rva;
                      best_idx = static_cast<int32_t>(i);
                    }
                  }
                }
                if (best_idx >= 0) {
                  out->saddr = reinterpret_cast<void *>(image_base + best);
                  int64_t names_off = rva_off(names_rva);
                  int64_t ords_off = rva_off(ords_rva);
                  if (names_off >= 0 && ords_off >= 0) {
                    for (uint32_t i = 0; i < num_names; ++i) {
                      if (ords_off + i * 2 + 2 > read_got ||
                          names_off + i * 4 + 4 > read_got)
                        break;
                      if (read_u16(img + ords_off + i * 2) !=
                          static_cast<uint16_t>(best_idx))
                        continue;
                      uint32_t name_rva =
                          read_u32(img + names_off + i * 4);
                      int64_t name_off = rva_off(name_rva);
                      if (name_off < 0 || name_off >= read_got)
                        break;
                      size_t n = 0;
                      while (name_off + static_cast<int64_t>(n) <
                                 read_got &&
                             img[name_off + n] != 0 &&
                             n + 1 < sizeof(dl_addr_sname)) {
                        dl_addr_sname[n] =
                            static_cast<char>(img[name_off + n]);
                        ++n;
                      }
                      dl_addr_sname[n] = '\0';
                      if (n > 0)
                        out->sname = dl_addr_sname;
                      break;
                    }
                  }
                }
              }
            }
          }
          if (img != nullptr)
            heap_free(img);
          ::CloseHandle(h);
        }
        return 0;
      }
    }
  }
  if (static_cast<const unsigned char *>(addr) < base)
    return ENOENT;
  uintptr_t target_rva = static_cast<uintptr_t>(
      static_cast<const unsigned char *>(addr) - base);
  uint32_t pe_off = read_u32(base + 0x3c);
  if (pe_off > 0x100000 || !buffer_accessible(base + pe_off, 24 + 96, false))
    return ENOENT;
  const unsigned char *pe = base + pe_off;
  if (pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0)
    return ENOENT;
  const unsigned char *opt = pe + 24; // COFF header is 20 bytes
  if (read_u16(opt) != 0x10b)         // PE32
    return ENOENT;
  uint32_t image_size = read_u32(opt + 56);
  if (image_size == 0 || target_rva >= image_size)
    return ENOENT;
  out->fbase = const_cast<unsigned char *>(base);
  // Module path.
  {
    WCHAR wide[512];
    DWORD got = ::GetModuleFileNameW(
        const_cast<unsigned char *>(base), wide, 512);
    if (got > 0 && got < 512) {
      __wince_utf16_to_utf8(dl_addr_fname, sizeof(dl_addr_fname), wide);
      for (char *p = dl_addr_fname; *p != '\0'; ++p)
        if (*p == '\\')
          *p = '/';
      out->fname = dl_addr_fname;
    }
  }
  // Export directory: first data directory entry.
  uint32_t num_dirs = read_u32(opt + 92);
  if (num_dirs == 0)
    return 0;
  uint32_t export_rva = read_u32(opt + 96);
  uint32_t export_size = read_u32(opt + 100);
  if (export_rva == 0 || export_rva + 40 > image_size ||
      !buffer_accessible(base + export_rva, 40, false))
    return 0;
  const unsigned char *exp = base + export_rva;
  uint32_t num_funcs = read_u32(exp + 20);
  uint32_t num_names = read_u32(exp + 24);
  uint32_t funcs_rva = read_u32(exp + 28);
  uint32_t names_rva = read_u32(exp + 32);
  uint32_t ordinals_rva = read_u32(exp + 36);
  if (num_funcs > 65536 || num_names > num_funcs ||
      funcs_rva + num_funcs * 4 > image_size ||
      !buffer_accessible(base + funcs_rva, num_funcs * 4, false))
    return 0;
  // Nearest function RVA at or below the target.  Forwarders
  // (RVA inside the export directory) are not code addresses.
  uint32_t best_rva = 0;
  int32_t best_index = -1;
  for (uint32_t i = 0; i < num_funcs; ++i) {
    uint32_t rva = read_u32(base + funcs_rva + i * 4);
    if (rva == 0 || rva > target_rva)
      continue;
    if (rva >= export_rva && rva < export_rva + export_size)
      continue;
    if (rva >= best_rva) {
      best_rva = rva;
      best_index = static_cast<int32_t>(i);
    }
  }
  if (best_index < 0)
    return 0;
  out->saddr = const_cast<unsigned char *>(base + best_rva);
  // Name for that ordinal, when it has one.
  if (num_names > 0 && names_rva + num_names * 4 <= image_size &&
      ordinals_rva + num_names * 2 <= image_size &&
      buffer_accessible(base + names_rva, num_names * 4, false) &&
      buffer_accessible(base + ordinals_rva, num_names * 2, false)) {
    for (uint32_t i = 0; i < num_names; ++i) {
      if (read_u16(base + ordinals_rva + i * 2) !=
          static_cast<uint16_t>(best_index))
        continue;
      uint32_t name_rva = read_u32(base + names_rva + i * 4);
      if (name_rva >= image_size ||
          !buffer_accessible(base + name_rva, 1, false))
        break;
      size_t n = 0;
      while (name_rva + n < image_size && base[name_rva + n] != 0 &&
             n + 1 < sizeof(dl_addr_sname)) {
        dl_addr_sname[n] = static_cast<char>(base[name_rva + n]);
        ++n;
      }
      dl_addr_sname[n] = '\0';
      if (n > 0)
        out->sname = dl_addr_sname;
      break;
    }
  }
  return 0;
}

namespace {

[[maybe_unused]] constexpr int32_t UTIME_NOW_V = (1 << 30) - 1;
[[maybe_unused]] constexpr int32_t UTIME_OMIT_V = (1 << 30) - 2;

int set_times_handle(HANDLE h, const TimeSpecPair *times) {
  WINCE_FILETIME cur_access{0, 0}, cur_write{0, 0};
  bool have_cur =
      ::GetFileTime(h, nullptr, &cur_access, &cur_write) != 0;
  WINCE_FILETIME access_ft{0, 0}, write_ft{0, 0};
  const WINCE_FILETIME *access_p = nullptr;
  const WINCE_FILETIME *write_p = nullptr;
  bool have_now = false;
  int64_t now_sec = 0;
  int32_t now_nsec = 0;
  for (int i = 0; i < 2; ++i) {
    WINCE_FILETIME *dst = i == 0 ? &access_ft : &write_ft;
    const WINCE_FILETIME **pp = i == 0 ? &access_p : &write_p;
    if (times == nullptr || times[i].nsec == UTIME_NOW_V) {
      if (!have_now) {
        int64_t ns = realtime_ns();
        now_sec = ns / 1000000000LL;
        now_nsec = static_cast<int32_t>(ns % 1000000000LL);
        have_now = true;
      }
      *dst = parts_to_filetime(now_sec, now_nsec);
      *pp = dst;
    } else if (times[i].nsec == UTIME_OMIT_V) {
      if (have_cur) {
        *dst = i == 0 ? cur_access : cur_write;
        *pp = dst;
      }
    } else {
      if (times[i].nsec < 0 || times[i].nsec >= 1000000000)
        return EINVAL;
      *dst = parts_to_filetime(times[i].sec, times[i].nsec);
      *pp = dst;
    }
  }
  return ::SetFileTime(h, nullptr, access_p, write_p) ? 0 : last_errno();
}

} // namespace

int utimens_at(int dirfd, const char *path, const TimeSpecPair *times) {
  int error = 0;
  char *resolved = resolve_at(dirfd, path, &error);
  if (resolved == nullptr)
    return error;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  heap_free(resolved);
  if (wide == nullptr)
    return error;
  HANDLE h = ::CreateFileW(wide, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_RW,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                           nullptr);
  heap_free(wide);
  if (h == INVALID_HANDLE_VALUE)
    return last_errno();
  int rc = set_times_handle(h, times);
  ::CloseHandle(h);
  return rc;
}

int utimens_fd(int fd, const TimeSpecPair *times) {
  HANDLE h = fd_handle(fd);
  if (h != nullptr) {
    int rc = set_times_handle(h, times);
    if (rc != EACCES)
      return rc;
    /* SetFileTime needs a write-access handle; an O_RDONLY fd
     * fails EACCES on device (probe55) where POSIX futimens on a
     * read-only fd succeeds for the owner.  Fall through to the
     * path form, which opens GENERIC_READ|GENERIC_WRITE. */
  }
  const char *path = fd_path(fd);
  if (path == nullptr)
    return fd_is_open(fd) ? EINVAL : EBADF;
  return utimens_at(AT_FDCWD_VALUE, path, times);
}

namespace {

int statvfs_resolved(const char *resolved, StatvfsResult *out) {
  // GetDiskFreeSpaceExW wants a directory; walk up from a file.
  char dir[MAX_PATH_UTF8];
  size_t len = str_len(resolved);
  if (len + 1 > sizeof(dir))
    return ENAMETOOLONG;
  inline_memcpy(dir, resolved, len + 1);
  for (;;) {
    StatResult st;
    int rc = stat_resolved(dir, &st);
    if (rc != 0)
      return rc;
    if ((st.mode & 0170000) == S_IFDIR_V)
      break;
    char *slash = nullptr;
    for (char *p = dir; *p != '\0'; ++p)
      if (*p == '/')
        slash = p;
    if (slash == nullptr || slash == dir) {
      dir[0] = '/';
      dir[1] = '\0';
    } else {
      *slash = '\0';
    }
  }
  int error = 0;
  WCHAR *wide = resolved_to_utf16(dir, &error);
  if (wide == nullptr)
    return error;
  uint64_t free_avail = 0, total = 0, total_free = 0;
  BOOL ok = ::GetDiskFreeSpaceExW(wide, &free_avail, &total, &total_free);
  int rc = ok ? 0 : last_errno();
  heap_free(wide);
  if (rc != 0)
    return rc;
  // Byte counts only from the OS: f_bsize/f_frsize are 1 and the
  // block counts are byte counts (entrypoint fills those fields).
  out->blocks = total;
  out->bfree = total_free;
  out->bavail = free_avail;
  return 0;
}

} // namespace

int statvfs_path(const char *path, StatvfsResult *out) {
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return error;
  int rc = statvfs_resolved(resolved, out);
  heap_free(resolved);
  return rc;
}

int statvfs_fd(int fd, StatvfsResult *out) {
  const char *path = fd_path(fd);
  if (path == nullptr)
    return fd_is_open(fd) ? EINVAL : EBADF;
  return statvfs_resolved(path, out);
}

ErrorOr<char *> realpath_resolved(const char *path) {
  int rc = validate_components(path);
  if (rc != 0)
    return Error(rc);
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return Error(error);
  StatResult st;
  rc = stat_resolved(resolved, &st);
  if (rc != 0) {
    heap_free(resolved);
    return Error(rc);
  }
  return resolved;
}

// --- mmap: VirtualAlloc copy, writeback on msync/munmap ---

namespace {

[[maybe_unused]] constexpr int MAX_MAPPINGS = 64;
// Public PROT_*/MAP_* values (wince/sys-mman-macros.h).
[[maybe_unused]] constexpr int PROT_READ_V = 0x1;
[[maybe_unused]] constexpr int PROT_WRITE_V = 0x2;
[[maybe_unused]] constexpr int PROT_EXEC_V = 0x4;
[[maybe_unused]] constexpr int MAP_SHARED_V = 0x01;
[[maybe_unused]] constexpr int MAP_PRIVATE_V = 0x02;
[[maybe_unused]] constexpr int MAP_FIXED_V = 0x10;
[[maybe_unused]] constexpr int MAP_ANONYMOUS_V = 0x20;

struct Mapping {
  bool used = false;
  void *alloc_base = nullptr;
  size_t alloc_len = 0;
  char *base = nullptr;
  size_t len = 0;
  bool shared_file = false;
  char *path = nullptr;
  int64_t file_offset = 0;
  uint64_t writeback_len = 0;
  int prot = 0;
};
Mapping mappings[MAX_MAPPINGS];

DWORD page_protect(int prot) {
  if ((prot & PROT_EXEC_V) != 0)
    return PAGE_EXECUTE_READWRITE;
  if ((prot & PROT_WRITE_V) != 0)
    return PAGE_READWRITE;
  if ((prot & PROT_READ_V) != 0)
    return PAGE_READONLY;
  return PAGE_NOACCESS;
}

int mapping_writeback(Mapping *m, const char *from, size_t length,
                      int64_t file_off) {
  if (!m->shared_file || length == 0)
    return 0;
  auto fd = fd_open_flags(AT_FDCWD_VALUE, m->path, O_WRONLY_V);
  if (!fd.has_value())
    return fd.error();
  int rc = 0;
  auto sought = fd_seek(fd.value(), file_off, 0);
  if (!sought.has_value())
    rc = sought.error();
  size_t done = 0;
  while (rc == 0 && done < length) {
    IoResult put = fd_write(fd.value(), from + done, length - done);
    if (put.error != 0 || put.value == 0) {
      rc = put.error != 0 ? put.error : EIO;
      break;
    }
    done += put.value;
  }
  if (rc == 0)
    rc = fsync_fd(fd.value());
  fd_close(fd.value());
  return rc;
}

Mapping *find_mapping(const char *addr) {
  for (int i = 0; i < MAX_MAPPINGS; ++i) {
    Mapping *m = &mappings[i];
    if (m->used && addr >= m->base &&
        addr < m->base + static_cast<ptrdiff_t>(m->len))
      return m;
  }
  return nullptr;
}

} // namespace

ErrorOr<void *> mmap_impl(void *addr, size_t length, int prot, int flags,
                          int fd, int64_t offset) {
  if (length == 0 || offset < 0)
    return Error(EINVAL);
  if ((flags & (MAP_SHARED_V | MAP_PRIVATE_V)) == 0)
    return Error(EINVAL);
  bool anonymous = (flags & MAP_ANONYMOUS_V) != 0;
  if (!anonymous && __wince_posix2_mmap_ext != nullptr) {
    void *ring = __wince_posix2_mmap_ext(fd, offset, length);
    if (ring != nullptr)
      return ring;
  }
  const char *path = nullptr;
  uint64_t file_size = 0;
  if (!anonymous) {
    if (fd_kind(fd) != FdKind::FILE)
      return Error(EBADF);
    path = fd_path(fd);
    StatResult st;
    int rc = stat_fd(fd, &st);
    if (rc != 0)
      return Error(rc);
    file_size = st.size > 0 ? static_cast<uint64_t>(st.size) : 0;
  }

  size_t page = 4096;
  size_t alloc_len = (length + page - 1) & ~(page - 1);
  void *base = ::VirtualAlloc(addr, alloc_len, MEM_COMMIT | MEM_RESERVE,
                              PAGE_READWRITE);
  if (base == nullptr && addr != nullptr && (flags & MAP_FIXED_V) == 0)
    base = ::VirtualAlloc(nullptr, alloc_len, MEM_COMMIT | MEM_RESERVE,
                          PAGE_READWRITE);
  if (base == nullptr)
    return Error(ENOMEM);
  if ((flags & MAP_FIXED_V) != 0 && base != addr) {
    ::VirtualFree(base, 0, MEM_RELEASE);
    return Error(ENOMEM);
  }

  if (!anonymous && static_cast<uint64_t>(offset) < file_size) {
    uint64_t avail = file_size - static_cast<uint64_t>(offset);
    size_t to_read = avail < length ? static_cast<size_t>(avail) : length;
    auto saved_pos = fd_seek(fd, 0, 1);
    auto sought = fd_seek(fd, offset, 0);
    IoResult read_result{0, 0};
    if (sought.has_value())
      read_result = fd_read(fd, base, to_read);
    if (!sought.has_value() || read_result.error != 0) {
      int rc = sought.has_value() ? read_result.error : sought.error();
      if (saved_pos.has_value())
        fd_seek(fd, saved_pos.value(), 0);
      ::VirtualFree(base, 0, MEM_RELEASE);
      return Error(rc);
    }
    if (saved_pos.has_value())
      fd_seek(fd, saved_pos.value(), 0);
  }

  if (page_protect(prot) != PAGE_READWRITE) {
    DWORD old = 0;
    ::VirtualProtect(base, alloc_len, page_protect(prot), &old);
  }

  for (int i = 0; i < MAX_MAPPINGS; ++i) {
    if (!mappings[i].used) {
      Mapping *m = &mappings[i];
      *m = Mapping{};
      m->used = true;
      m->alloc_base = base;
      m->alloc_len = alloc_len;
      m->base = static_cast<char *>(base);
      m->len = length;
      m->prot = prot;
      m->shared_file = !anonymous && (flags & MAP_SHARED_V) != 0;
      m->file_offset = offset;
      if (path != nullptr) {
        m->path = str_dup(path);
        uint64_t avail = static_cast<uint64_t>(offset) < file_size
                             ? file_size - static_cast<uint64_t>(offset)
                             : 0;
        m->writeback_len = avail < length ? avail : length;
      }
      return base;
    }
  }
  ::VirtualFree(base, 0, MEM_RELEASE);
  return Error(ENOMEM);
}

int msync_impl(void *addr, size_t length) {
  Mapping *m = find_mapping(static_cast<const char *>(addr));
  if (m == nullptr)
    return ENOMEM;
  size_t start =
      static_cast<size_t>(static_cast<char *>(addr) - m->base);
  size_t avail = m->len - start;
  size_t n = length < avail ? length : avail;
  if (static_cast<uint64_t>(start) >= m->writeback_len)
    return 0;
  if (static_cast<uint64_t>(start + n) > m->writeback_len)
    n = static_cast<size_t>(m->writeback_len - start);
  return mapping_writeback(m, static_cast<const char *>(addr), n,
                           m->file_offset + static_cast<int64_t>(start));
}

int munmap_impl(void *addr, size_t length) {
  if (addr == nullptr || length == 0)
    return EINVAL;
  char *start = static_cast<char *>(addr);
  char *end = start + length;
  int rc = 0;
  for (int i = 0; i < MAX_MAPPINGS; ++i) {
    Mapping *m = &mappings[i];
    if (!m->used)
      continue;
    char *mstart = m->base;
    char *mend = m->base + m->len;
    if (end <= mstart || start >= mend)
      continue;
    char *cut_start = start > mstart ? start : mstart;
    char *cut_end = end < mend ? end : mend;
    if (m->shared_file) {
      size_t off = static_cast<size_t>(cut_start - mstart);
      size_t n = static_cast<size_t>(cut_end - cut_start);
      if (static_cast<uint64_t>(off) < m->writeback_len) {
        if (static_cast<uint64_t>(off + n) > m->writeback_len)
          n = static_cast<size_t>(m->writeback_len - off);
        int wrc = mapping_writeback(m, cut_start, n,
                                    m->file_offset +
                                        static_cast<int64_t>(off));
        if (wrc != 0)
          rc = wrc;
      }
    }
    if (cut_start == mstart && cut_end == mend) {
      void *alloc = m->alloc_base;
      heap_free(m->path);
      *m = Mapping{};
      bool still_used = false;
      for (int j = 0; j < MAX_MAPPINGS; ++j)
        if (mappings[j].used && mappings[j].alloc_base == alloc)
          still_used = true;
      if (!still_used)
        ::VirtualFree(alloc, 0, MEM_RELEASE);
    } else if (cut_start == mstart) {
      size_t delta = static_cast<size_t>(cut_end - mstart);
      m->base = cut_end;
      m->len -= delta;
      m->file_offset += static_cast<int64_t>(delta);
      m->writeback_len =
          m->writeback_len > delta ? m->writeback_len - delta : 0;
    } else if (cut_end == mend) {
      m->len = static_cast<size_t>(cut_start - mstart);
      if (m->writeback_len > m->len)
        m->writeback_len = m->len;
    } else {
      Mapping tail = *m;
      tail.base = cut_end;
      tail.len = static_cast<size_t>(mend - cut_end);
      size_t delta = static_cast<size_t>(cut_end - mstart);
      tail.file_offset += static_cast<int64_t>(delta);
      tail.writeback_len =
          m->writeback_len > delta ? m->writeback_len - delta : 0;
      tail.path = m->path != nullptr ? str_dup(m->path) : nullptr;
      m->len = static_cast<size_t>(cut_start - mstart);
      if (m->writeback_len > m->len)
        m->writeback_len = m->len;
      bool placed = false;
      for (int j = 0; j < MAX_MAPPINGS; ++j) {
        if (!mappings[j].used) {
          mappings[j] = tail;
          placed = true;
          break;
        }
      }
      if (!placed) {
        heap_free(tail.path);
        rc = ENOMEM;
      }
    }
  }
  return rc;
}

int mprotect_impl(void *addr, size_t length, int prot) {
  Mapping *m = find_mapping(static_cast<const char *>(addr));
  if (m == nullptr)
    return ENOMEM;
  DWORD old = 0;
  if (!::VirtualProtect(addr, length, page_protect(prot), &old))
    return last_errno();
  m->prot = prot;
  return 0;
}

// --- dlopen over LoadLibraryW/GetProcAddress ---

namespace {

struct DlHandle {
  HANDLE module;
  bool is_main;
};

// Per-thread since stage L4 (emutls): dlerror state must not leak
// between threads, matching libc-min.
thread_local char dl_error_buf[256];
thread_local bool dl_error_set = false;

void dl_set_error(const char *what, const char *name) {
  char *w = dl_error_buf;
  char *end = dl_error_buf + sizeof(dl_error_buf) - 1;
  const char *parts[3] = {what, ": ", name != nullptr ? name : "(null)"};
  for (int i = 0; i < 3; ++i)
    for (const char *p = parts[i]; *p != '\0' && w < end; ++p)
      *w++ = *p;
  *w = '\0';
  dl_error_set = true;
}

} // namespace

ErrorOr<void *> dl_open(const char *filename) {
  HANDLE module;
  if (filename == nullptr) {
    module = ::GetModuleHandleW(nullptr);
    if (module == nullptr) {
      dl_set_error("dlopen main module failed", nullptr);
      return Error(EIO);
    }
  } else {
    bool has_sep = false;
    for (const char *p = filename; *p != '\0'; ++p)
      if (*p == '/' || *p == '\\')
        has_sep = true;
    WCHAR *wide = nullptr;
    if (has_sep) {
      int error = 0;
      char *resolved = resolve_path(filename, &error);
      if (resolved == nullptr) {
        dl_set_error("dlopen path conversion failed", filename);
        return Error(error);
      }
      wide = resolved_to_utf16(resolved, &error);
      heap_free(resolved);
      if (wide == nullptr) {
        dl_set_error("dlopen path conversion failed", filename);
        return Error(error);
      }
    } else {
      // Bare module name: system search.
      size_t units = __wince_utf8_to_utf16_len(filename);
      wide = static_cast<WCHAR *>(heap_alloc((units + 1) * sizeof(WCHAR)));
      if (wide == nullptr) {
        dl_set_error("dlopen out of memory", filename);
        return Error(ENOMEM);
      }
      __wince_utf8_to_utf16(wide, units + 1, filename);
    }
    module = ::LoadLibraryW(wide);
    heap_free(wide);
    if (module == nullptr) {
      dl_set_error("dlopen failed", filename);
      return Error(last_errno());
    }
  }
  auto *h = static_cast<DlHandle *>(heap_alloc(sizeof(DlHandle)));
  if (h == nullptr) {
    if (filename != nullptr)
      ::FreeLibrary(module);
    dl_set_error("dlopen out of memory", filename);
    return Error(ENOMEM);
  }
  h->module = module;
  h->is_main = filename == nullptr;
  dl_error_set = false;
  return static_cast<void *>(h);
}

ErrorOr<void *> dl_sym(void *handle, const char *symbol) {
  if (symbol == nullptr) {
    dl_set_error("dlsym NULL symbol", nullptr);
    return Error(EINVAL);
  }
  HANDLE module;
  if (handle == nullptr) { // RTLD_DEFAULT: coredll only
    static const WCHAR coredll[] = {'c', 'o', 'r', 'e', 'd', 'l',
                                    'l', '.', 'd', 'l', 'l', 0};
    module = ::GetModuleHandleW(coredll);
    if (module == nullptr) {
      dl_set_error("dlsym: coredll not loaded", symbol);
      return Error(EIO);
    }
  } else if (handle == reinterpret_cast<void *>(static_cast<intptr_t>(-1))) {
    dl_set_error("dlsym RTLD_NEXT unsupported", symbol);
    return Error(ENOSYS);
  } else {
    module = static_cast<DlHandle *>(handle)->module;
  }

  void *addr;
  if (symbol[0] == '#' && symbol[1] != '\0') {
    long ordinal = 0;
    for (const char *p = symbol + 1; *p != '\0'; ++p) {
      if (*p < '0' || *p > '9') {
        dl_set_error("dlsym bad ordinal", symbol);
        return Error(EINVAL);
      }
      ordinal = ordinal * 10 + (*p - '0');
    }
    addr = ::GetProcAddressW(
        module, reinterpret_cast<const WCHAR *>(
                    static_cast<uintptr_t>(ordinal)));
  } else {
    addr = ::GetProcAddressA(module, symbol);
  }
  if (addr == nullptr) {
    dl_set_error("dlsym failed", symbol);
    return Error(last_errno());
  }
  dl_error_set = false;
  return addr;
}

int dl_close(void *handle) {
  if (handle == nullptr ||
      handle == reinterpret_cast<void *>(static_cast<intptr_t>(-1))) {
    dl_set_error("dlclose bad handle", nullptr);
    return EINVAL;
  }
  auto *h = static_cast<DlHandle *>(handle);
  int rc = 0;
  if (!h->is_main && !::FreeLibrary(h->module)) {
    dl_set_error("dlclose failed", nullptr);
    rc = last_errno();
  }
  heap_free(h);
  return rc;
}

char *dl_error() {
  if (!dl_error_set)
    return nullptr;
  dl_error_set = false;
  return dl_error_buf;
}

int get_entropy(void *buf, size_t len) {
  if (buf == nullptr)
    return EFAULT;
  auto *p = static_cast<unsigned char *>(buf);
  while (len > 0) {
    unsigned int r = 0;
    if (::rand_s(&r) != 0)
      return EIO; // no fallback: entropy unavailable, say so
    size_t chunk = len < sizeof(r) ? len : sizeof(r);
    inline_memcpy(p, &r, chunk);
    p += chunk;
    len -= chunk;
  }
  return 0;
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

// B1/B6 base contracts for os::wince (rust/os-wince-report.md 4.4).
extern "C" {

// Duplicate a handle in this process.  Returns the new handle or
// nullptr with errno set.  QEMU-measured: DuplicateHandle @1535
// with the desktop current-process pseudo-handle (HANDLE)-1
// fails EBADF on this device, so duplication goes through the
// fd layer (duplicate_handle in fd.cpp): known file handles are
// reopen-cloned (Partial: second description, same starting
// position), foreign handles use a runtime-resolved
// GetCurrentProcess when available, else ENOTSUP.
void *__wince_duplicate_handle(void *handle) {
  using namespace LIBC_NAMESPACE::wince;
  int error = 0;
  HANDLE dup = duplicate_handle(static_cast<HANDLE>(handle), &error);
  if (dup == nullptr)
    LIBC_NAMESPACE::libc_errno = error;
  return dup;
}

// Layout is __wince_stat_ext_result in contracts.h.  `kind`:
// 0=regular file, 1=directory, 2=fifo marker, 3=unix-socket
// marker, 4=symlink marker, 5=hard-link marker, 6=socket fd,
// 7=pipe fd, 8=synthetic sink (debug/null/console/extension).
// This field was `reserved` (always 0) before directories/
// markers were reported, so old readers see a value they ignored.
using WinceStatExt = __wince_stat_ext_result;

// Native file information by path (fd < 0) or fd.  Returns 0 or
// an errno value.  volume/index/link values are the device's
// where it provides them; uniqueness is not guaranteed beyond
// what the filesystem reports.
//
// Directories: CreateFileW cannot open one for
// GetFileInformationByHandle on CE, so the directory branch
// reads GetFileAttributesW + FindFirstFileW on the directory
// itself (its FIND_DATA carries the times); volume_serial and
// file_index are 0 there -- the filesystem does not offer them
// for a directory through these entry points, and inventing a
// value would break the uniqueness reading of the field.
// Marker files (fifo/unix/link) are regular files natively:
// their native information is reported as-is and `kind` says
// what the compat layer makes of them, matching stat's
// S_IFIFO/S_IFSOCK/S_IFLNK.  Non-file fds (socket/pipe/sinks)
// report kind with zeroed native fields instead of EINVAL:
// "no native file behind this fd" is information, not an error
// in the query.
int __wince_stat_ext(int fd, const char *path, WinceStatExt *out) {
  using namespace LIBC_NAMESPACE::wince;
  if (out == nullptr)
    return EINVAL;
  *out = WinceStatExt{};
  auto fill = [out](const BY_HANDLE_FILE_INFORMATION &info) {
    out->attributes = info.file_attributes;
    out->volume_serial = info.volume_serial_number;
    out->creation_filetime =
        (static_cast<uint64_t>(info.creation_time.high) << 32) |
        info.creation_time.low;
    out->access_filetime =
        (static_cast<uint64_t>(info.last_access_time.high) << 32) |
        info.last_access_time.low;
    out->write_filetime =
        (static_cast<uint64_t>(info.last_write_time.high) << 32) |
        info.last_write_time.low;
    out->file_index = (static_cast<uint64_t>(info.file_index_high) << 32) |
                      info.file_index_low;
    out->size = (static_cast<uint64_t>(info.file_size_high) << 32) |
                info.file_size_low;
    out->number_of_links = info.number_of_links;
  };
  auto kind_of_marker = [](int marker) -> uint32_t {
    // marker_kind: 1=fifo 2=unix 3=symlink 4=hardlink.
    return marker == 1 ? 2 : marker == 2 ? 3 : static_cast<uint32_t>(marker);
  };
  // Directory (or root) by resolved path.
  auto fill_directory = [out](const char *resolved) -> int {
    out->kind = 1;
    out->number_of_links = 1;
    if (resolved[0] == '/' && resolved[1] == '\0') {
      out->attributes = FILE_ATTRIBUTE_DIRECTORY;
      return 0; // root: no FIND_DATA, times stay 0
    }
    int error = 0;
    WCHAR *wide = resolved_to_utf16(resolved, &error);
    if (wide == nullptr)
      return error;
    DWORD attrs = ::GetFileAttributesW(wide);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
      int rc = last_errno();
      heap_free(wide);
      return rc;
    }
    out->attributes = attrs;
    FIND_DATA find;
    HANDLE search = ::FindFirstFileW(wide, &find);
    heap_free(wide);
    if (search != INVALID_HANDLE_VALUE) {
      out->creation_filetime =
          (static_cast<uint64_t>(find.creation_time.high) << 32) |
          find.creation_time.low;
      out->access_filetime =
          (static_cast<uint64_t>(find.last_access_time.high) << 32) |
          find.last_access_time.low;
      out->write_filetime =
          (static_cast<uint64_t>(find.last_write_time.high) << 32) |
          find.last_write_time.low;
      ::FindClose(search);
    }
    return 0;
  };
  if (fd >= 0) {
    if (!fd_is_open(fd))
      return EBADF;
    switch (fd_kind(fd)) {
    case FdKind::DIR: {
      const char *dir_path = fd_path(fd);
      return dir_path != nullptr ? fill_directory(dir_path) : EINVAL;
    }
    case FdKind::SOCKET:
      out->kind = 6;
      out->number_of_links = 1;
      return 0;
    case FdKind::PIPE_FILE:
      out->kind = 7;
      out->number_of_links = 1;
      return 0;
    case FdKind::FILE:
      break; // native path below
    default:
      out->kind = 8;
      out->number_of_links = 1;
      return 0;
    }
    HANDLE h = fd_handle(fd);
    if (h == nullptr)
      return EINVAL;
    BY_HANDLE_FILE_INFORMATION info;
    if (!::GetFileInformationByHandle(h, &info))
      return last_errno();
    fill(info);
    const char *file_path = fd_path(fd);
    if (file_path != nullptr)
      out->kind = kind_of_marker(marker_kind(file_path));
    return 0;
  }
  if (path == nullptr)
    return EINVAL;
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return error;
  // Directory check first: the CreateFileW below cannot open
  // one.  The root resolves to the chroot root or "/" itself.
  {
    WCHAR *wide = resolved_to_utf16(resolved, &error);
    if (wide == nullptr) {
      heap_free(resolved);
      return error;
    }
    DWORD attrs = ::GetFileAttributesW(wide);
    heap_free(wide);
    if (attrs != INVALID_FILE_ATTRIBUTES &&
        (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
      int rc = fill_directory(resolved);
      heap_free(resolved);
      return rc;
    }
    if (attrs == INVALID_FILE_ATTRIBUTES) {
      int rc = last_errno();
      heap_free(resolved);
      return rc;
    }
  }
  int marker = marker_kind(resolved);
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  heap_free(resolved);
  if (wide == nullptr)
    return error;
  HANDLE h = ::CreateFileW(wide, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                           nullptr);
  heap_free(wide);
  if (h == INVALID_HANDLE_VALUE)
    return last_errno();
  BY_HANDLE_FILE_INFORMATION info;
  BOOL ok = ::GetFileInformationByHandle(h, &info);
  int saved = ok ? 0 : last_errno();
  ::CloseHandle(h);
  if (!ok)
    return saved;
  fill(info);
  out->kind = kind_of_marker(marker);
  return 0;
}


// Rust shape over __wince_stat_ext + the POSIX stat result
// (contracts.h): one query filling both, 0 or -1+errno.  A stat
// the POSIX layer can answer must not fail here: when the native
// query has nothing to say about a synthetic object, the native
// fields are the synthesized ones (attributes from the mode's
// read-only bit / directory bit, times from the stat result
// converted back to FILETIME ticks, size from st_size).
namespace {

uint64_t filetime_ticks(int64_t unix_sec, int32_t nsec) {
  if (unix_sec <= 0 && nsec == 0)
    return 0;
  // FILETIME epoch 1601 -> Unix epoch offset in 100ns ticks.
  constexpr int64_t EPOCH_DIFF_TICKS = 116444736000000000LL;
  int64_t ticks = unix_sec * 10000000LL + nsec / 100 + EPOCH_DIFF_TICKS;
  return ticks > 0 ? static_cast<uint64_t>(ticks) : 0;
}

int fill_stat_ex(const LIBC_NAMESPACE::wince::StatResult &st,
                 const WinceStatExt *native_ext, void *stat_out,
                 __wince_native_file_attr *native_out) {
  using namespace LIBC_NAMESPACE::wince;
  auto *buf = static_cast<struct stat *>(stat_out);
  *buf = {};
  buf->st_dev = static_cast<dev_t>(st.dev);
  buf->st_ino = static_cast<ino_t>(st.ino);
  buf->st_mode = static_cast<mode_t>(st.mode);
  buf->st_nlink = static_cast<nlink_t>(st.nlink);
  buf->st_uid = static_cast<uid_t>(complete::identity_euid());
  buf->st_gid = static_cast<gid_t>(complete::identity_egid());
  buf->st_rdev = 0;
  buf->st_size = static_cast<off_t>(st.size);
  buf->st_atim.tv_sec = static_cast<time_t>(st.atime_sec);
  buf->st_atim.tv_nsec = st.atime_nsec;
  buf->st_mtim.tv_sec = static_cast<time_t>(st.mtime_sec);
  buf->st_mtim.tv_nsec = st.mtime_nsec;
  buf->st_ctim.tv_sec = static_cast<time_t>(st.ctime_sec);
  buf->st_ctim.tv_nsec = st.ctime_nsec;
  buf->st_blksize = 4096;
  buf->st_blocks = static_cast<blkcnt_t>((st.size + 511) / 512);
  if (native_out != nullptr) {
    *native_out = __wince_native_file_attr{};
    if (native_ext != nullptr) {
      native_out->attributes = native_ext->attributes;
      native_out->reserved = native_ext->kind;
      native_out->creation_ticks = native_ext->creation_filetime;
      native_out->access_ticks = native_ext->access_filetime;
      native_out->write_ticks = native_ext->write_filetime;
      native_out->file_size = native_ext->size;
    }
    if (native_out->attributes == 0) {
      // Synthetic object: synthesize from the POSIX result.
      uint32_t attrs = 0x80u; // NORMAL
      if ((st.mode & 0170000u) == 0040000u)
        attrs = 0x10u; // DIRECTORY
      else if ((st.mode & 0200u) == 0)
        attrs = 0x01u; // READONLY
      native_out->attributes = attrs;
    }
    if (native_out->creation_ticks == 0 && st.has_btime)
      native_out->creation_ticks = filetime_ticks(st.btime_sec, st.btime_nsec);
    if (native_out->access_ticks == 0)
      native_out->access_ticks = filetime_ticks(st.atime_sec, st.atime_nsec);
    if (native_out->write_ticks == 0)
      native_out->write_ticks = filetime_ticks(st.mtime_sec, st.mtime_nsec);
    if (native_out->file_size == 0 && st.size > 0)
      native_out->file_size = static_cast<uint64_t>(st.size);
  }
  return 0;
}

} // namespace

int __wince_stat_ex(const char *path, int follow, void *stat_out,
                    __wince_native_file_attr *native_out) {
  using namespace LIBC_NAMESPACE::wince;
  if (path == nullptr || stat_out == nullptr) {
    LIBC_NAMESPACE::libc_errno = EFAULT;
    return -1;
  }
  StatResult st;
  int rc = stat_at_flags(AT_FDCWD_VALUE, path, &st, follow != 0);
  if (rc != 0) {
    LIBC_NAMESPACE::libc_errno = rc;
    return -1;
  }
  // Native side: resolve link markers first when following, so
  // the native attributes are the target's, not the marker's.
  WinceStatExt ext{};
  const WinceStatExt *ext_ptr = nullptr;
  if (follow != 0) {
    int error = 0;
    char *resolved = resolve_path(path, &error);
    if (resolved != nullptr) {
      for (int depth = 0; depth < 8; ++depth) {
        char target[1024];
        if (link_read_resolved(resolved, target, sizeof(target)) != 3)
          break;
        char *next = link_target_resolved(resolved, target, &error);
        if (next == nullptr)
          break;
        heap_free(resolved);
        resolved = next;
      }
      if (__wince_stat_ext(-1, resolved, &ext) == 0)
        ext_ptr = &ext;
      heap_free(resolved);
    }
  } else if (__wince_stat_ext(-1, path, &ext) == 0) {
    ext_ptr = &ext;
  }
  return fill_stat_ex(st, ext_ptr, stat_out, native_out);
}

int __wince_fstat_ex(int fd, void *stat_out,
                     __wince_native_file_attr *native_out) {
  using namespace LIBC_NAMESPACE::wince;
  if (stat_out == nullptr) {
    LIBC_NAMESPACE::libc_errno = EFAULT;
    return -1;
  }
  StatResult st;
  int rc = stat_fd(fd, &st);
  if (rc != 0) {
    LIBC_NAMESPACE::libc_errno = rc;
    return -1;
  }
  WinceStatExt ext{};
  const WinceStatExt *ext_ptr =
      __wince_stat_ext(fd, nullptr, &ext) == 0 ? &ext : nullptr;
  return fill_stat_ex(st, ext_ptr, stat_out, native_out);
}

} // extern "C"
