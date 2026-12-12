/*===-- posix.c - stat/dir/mmap/dlopen POSIX layer ----------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Phase 2c: the POSIX surface std::filesystem (POSIX path, since
 * _LIBCPP_WIN32API is off for __WINCE__) and ordinary OSS need on top
 * of the fd layer in file.c:
 *
 *   stat/lstat/fstat/fstatat, mkdir/mkdirat, rmdir, chmod/fchmod/
 *   fchmodat, opendir/fdopendir/readdir/closedir/rewinddir/dirfd,
 *   truncate/ftruncate, fsync/fdatasync, utimensat/futimens/utimes,
 *   statvfs/fstatvfs, link/symlink/readlink (ENOSYS: no symlinks or
 *   hard links on this filesystem), realpath, pathconf/sysconf,
 *   faccessat/unlinkat/renameat, mmap/munmap/mprotect/msync/madvise,
 *   dlopen/dlsym/dlclose/dlerror.
 *
 * Device entry points (ordinals confirmed against the generated
 * coredll.def, read-only reference; see coredll.def): CreateDirectoryW
 * @160, RemoveDirectoryW @161, FindFirstFileW @167,
 * SetFileAttributesW @169, GetFileInformationByHandle @174,
 * FlushFileBuffers @175, GetFileTime @176, SetFileTime @177,
 * SetEndOfFile @178, FindClose @180, FindNextFileW @181,
 * GetDiskFreeSpaceExW @184, VirtualAlloc @524, VirtualFree @525,
 * VirtualProtect @526, LoadLibraryW @528, FreeLibrary @529,
 * GetProcAddressW @530, GetProcAddressA @1230.
 *
 * Honest limits (also in the public headers): no permission bits
 * beyond the read-only attribute, no owners, no symlinks, directory
 * enumeration is a snapshot, mmap is a VirtualAlloc copy with
 * writeback on msync/munmap only (MAP_SHARED is not coherent).
 *
 *===----------------------------------------------------------------------===*/

#include "libc_internal.h"

#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h> /* rename */
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <unistd.h>

/* FILETIME (100ns since 1601) <-> timespec (since 1970). */
#define FILETIME_EPOCH_OFFSET_100NS 116444736000000000LL

static struct timespec filetime_to_timespec(WINCE_FILETIME ft) {
  int64_t v = ((int64_t)ft.high << 32) | (uint32_t)ft.low;
  int64_t unix100 = v - FILETIME_EPOCH_OFFSET_100NS;
  struct timespec ts;
  ts.tv_sec = (time_t)(unix100 / 10000000LL);
  int64_t rem = unix100 % 10000000LL;
  if (rem < 0) {
    rem += 10000000LL;
    ts.tv_sec -= 1;
  }
  ts.tv_nsec = (long)(rem * 100);
  if (v == 0) { /* unset on the device: report the epoch, not 1601 */
    ts.tv_sec = 0;
    ts.tv_nsec = 0;
  }
  return ts;
}

static WINCE_FILETIME timespec_to_filetime(struct timespec ts) {
  int64_t v = (int64_t)ts.tv_sec * 10000000LL + ts.tv_nsec / 100 +
              FILETIME_EPOCH_OFFSET_100NS;
  WINCE_FILETIME ft;
  ft.low = (DWORD)(uint64_t)v;
  ft.high = (DWORD)((uint64_t)v >> 32);
  return ft;
}

static mode_t mode_from_attrs(DWORD attrs) {
  if (attrs & WINCE_FILE_ATTRIBUTE_DIRECTORY)
    return S_IFDIR | 0755;
  mode_t m = S_IFREG | 0644;
  if (attrs & WINCE_FILE_ATTRIBUTE_READONLY)
    m = S_IFREG | 0444;
  return m;
}

static void fill_stat(struct stat *buf, DWORD attrs, WINCE_FILETIME atime,
                      WINCE_FILETIME mtime, WINCE_FILETIME ctime,
                      uint64_t size, uint64_t dev, uint64_t ino,
                      uint32_t nlink) {
  memset(buf, 0, sizeof(*buf));
  buf->st_dev = dev;
  buf->st_ino = ino;
  buf->st_mode = mode_from_attrs(attrs);
  buf->st_nlink = nlink != 0 ? nlink : 1;
  buf->st_size = (long long)size;
  buf->st_blksize = 4096;
  buf->st_blocks = (blkcnt_t)((size + 511) / 512);
  buf->st_atim = filetime_to_timespec(atime);
  buf->st_mtim = filetime_to_timespec(mtime);
  buf->st_ctim = filetime_to_timespec(ctime);
}

/* stat an already-resolved absolute '/'-path. */
static int stat_resolved(const char *resolved, struct stat *buf) {
  if (strcmp(resolved, "/") == 0) {
    WINCE_FILETIME zero = {0, 0};
    fill_stat(buf, WINCE_FILE_ATTRIBUTE_DIRECTORY, zero, zero, zero, 0, 0,
              1, 1);
    return 0;
  }
  uint16_t *wide = __wince_resolved_to_utf16(resolved);
  if (wide == NULL)
    return -1;
  DWORD attrs = GetFileAttributesW(wide);
  if (attrs == WINCE_INVALID_FILE_ATTRIBUTES) {
    free(wide);
    return __wince_set_errno_from_last_error();
  }

  if (!(attrs & WINCE_FILE_ATTRIBUTE_DIRECTORY)) {
    /* Regular file: a handle gives size/times/index in one call. */
    HANDLE h = CreateFileW(wide, WINCE_GENERIC_READ,
                           WINCE_FILE_SHARE_RW,
                           NULL, WINCE_OPEN_EXISTING,
                           WINCE_FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != WINCE_INVALID_HANDLE_VALUE) {
      WINCE_BY_HANDLE_FILE_INFORMATION info;
      BOOL ok = GetFileInformationByHandle(h, &info);
      CloseHandle(h);
      if (ok) {
        uint64_t size = ((uint64_t)info.file_size_high << 32) |
                        info.file_size_low;
        uint64_t ino = ((uint64_t)info.file_index_high << 32) |
                       info.file_index_low;
        fill_stat(buf, info.file_attributes, info.last_access_time,
                  info.last_write_time, info.creation_time, size,
                  info.volume_serial_number, ino, info.number_of_links);
        free(wide);
        return 0;
      }
    }
  }

  /* Directory (or a file we could not open): FindFirstFileW on the
   * exact path carries attributes, times and size.  A path
   * containing '*' or '?' would be read as a pattern by the OS;
   * there is no escape mechanism we know of, so such names can
   * stat the wrong entry -- documented, not hidden. */
  WINCE_FIND_DATA data;
  HANDLE find = FindFirstFileW(wide, &data);
  free(wide);
  if (find == WINCE_INVALID_HANDLE_VALUE) {
    if (attrs & WINCE_FILE_ATTRIBUTE_DIRECTORY) {
      /* The directory exists (attributes said so) but enumeration
       * of the entry itself failed; report what we know. */
      WINCE_FILETIME zero = {0, 0};
      fill_stat(buf, attrs, zero, zero, zero, 0, 0, 0, 1);
      return 0;
    }
    return __wince_set_errno_from_last_error();
  }
  FindClose(find);
  uint64_t size =
      ((uint64_t)data.file_size_high << 32) | data.file_size_low;
  fill_stat(buf, data.file_attributes, data.last_access_time,
            data.last_write_time, data.creation_time,
            (data.file_attributes & WINCE_FILE_ATTRIBUTE_DIRECTORY) ? 0
                                                                    : size,
            0, 0, 1);
  return 0;
}

int stat(const char *path, struct stat *buf) {
  if (buf == NULL) {
    errno = EFAULT;
    return -1;
  }
  char *resolved = __wince_resolve_path(path);
  if (resolved == NULL)
    return -1;
  int rc = stat_resolved(resolved, buf);
  free(resolved);
  return rc;
}

/* No symlinks on this filesystem: lstat is stat. */
int lstat(const char *path, struct stat *buf) { return stat(path, buf); }

int fstatat(int dirfd, const char *path, struct stat *buf, int flags) {
  (void)flags; /* AT_SYMLINK_NOFOLLOW: nothing to not follow */
  if (buf == NULL) {
    errno = EFAULT;
    return -1;
  }
  char *resolved = __wince_resolve_at(dirfd, path);
  if (resolved == NULL)
    return -1;
  int rc = stat_resolved(resolved, buf);
  free(resolved);
  return rc;
}

int fstat(int fd, struct stat *buf) {
  if (buf == NULL) {
    errno = EFAULT;
    return -1;
  }
  int kind = __wince_fd_kind(fd);
  if (kind == WINCE_FD_FREE) {
    errno = EBADF;
    return -1;
  }
  if (kind == WINCE_FD_FILE) {
    WINCE_BY_HANDLE_FILE_INFORMATION info;
    if (GetFileInformationByHandle(__wince_fd_handle(fd), &info)) {
      uint64_t size =
          ((uint64_t)info.file_size_high << 32) | info.file_size_low;
      uint64_t ino = ((uint64_t)info.file_index_high << 32) |
                     info.file_index_low;
      fill_stat(buf, info.file_attributes, info.last_access_time,
                info.last_write_time, info.creation_time, size,
                info.volume_serial_number, ino, info.number_of_links);
      return 0;
    }
    /* Fall through to the path if the handle query failed. */
  }
  const char *path = __wince_fd_path(fd);
  if (path != NULL)
    return stat_resolved(path, buf);
  /* stdio debug/null endpoints: a character device of size 0. */
  WINCE_FILETIME zero = {0, 0};
  fill_stat(buf, 0, zero, zero, zero, 0, 0, 0, 1);
  buf->st_mode = S_IFCHR | 0620;
  return 0;
}

static int mkdir_resolved(const char *resolved) {
  if (strcmp(resolved, "/") == 0) {
    errno = EEXIST;
    return -1;
  }
  uint16_t *wide = __wince_resolved_to_utf16(resolved);
  if (wide == NULL)
    return -1;
  BOOL ok = CreateDirectoryW(wide, NULL);
  free(wide);
  return ok ? 0 : __wince_set_errno_from_last_error();
}

int mkdir(const char *path, mode_t mode) {
  (void)mode; /* no permission bits to apply */
  char *resolved = __wince_resolve_path(path);
  if (resolved == NULL)
    return -1;
  int rc = mkdir_resolved(resolved);
  free(resolved);
  return rc;
}

int mkdirat(int dirfd, const char *path, mode_t mode) {
  (void)mode;
  char *resolved = __wince_resolve_at(dirfd, path);
  if (resolved == NULL)
    return -1;
  int rc = mkdir_resolved(resolved);
  free(resolved);
  return rc;
}

static int rmdir_resolved(const char *resolved) {
  if (strcmp(resolved, "/") == 0) {
    errno = EBUSY;
    return -1;
  }
  uint16_t *wide = __wince_resolved_to_utf16(resolved);
  if (wide == NULL)
    return -1;
  DWORD attrs = GetFileAttributesW(wide);
  if (attrs == WINCE_INVALID_FILE_ATTRIBUTES) {
    free(wide);
    return __wince_set_errno_from_last_error();
  }
  if (!(attrs & WINCE_FILE_ATTRIBUTE_DIRECTORY)) {
    free(wide);
    errno = ENOTDIR;
    return -1;
  }
  /* Same FSD-busy sharing violation as DeleteFileW can hit a
   * just-renamed directory; retry with the file.c backoff. */
  static const DWORD backoff_ms[] = {5, 10, 20, 40, 80, 160, 320, 640};
  int rc = -1;
  for (size_t i = 0;; ++i) {
    if (RemoveDirectoryW(wide)) {
      rc = 0;
      break;
    }
    DWORD err = GetLastError();
    if ((err != WINCE_ERROR_SHARING_VIOLATION &&
         err != WINCE_ERROR_LOCK_VIOLATION) ||
        i >= sizeof(backoff_ms) / sizeof(backoff_ms[0])) {
      errno = __wince_errno_from_win32(err);
      break;
    }
    Sleep(backoff_ms[i]);
  }
  free(wide);
  return rc;
}

int rmdir(const char *path) {
  char *resolved = __wince_resolve_path(path);
  if (resolved == NULL)
    return -1;
  int rc = rmdir_resolved(resolved);
  free(resolved);
  return rc;
}

/* chmod only toggles the read-only attribute (the one permission
 * bit the filesystem has): any write bit in mode clears it, no
 * write bit sets it.  Other attributes are preserved. */
static int chmod_resolved(const char *resolved, mode_t mode) {
  uint16_t *wide = __wince_resolved_to_utf16(resolved);
  if (wide == NULL)
    return -1;
  DWORD attrs = GetFileAttributesW(wide);
  if (attrs == WINCE_INVALID_FILE_ATTRIBUTES) {
    free(wide);
    return __wince_set_errno_from_last_error();
  }
  DWORD next = attrs;
  if (mode & 0222)
    next &= ~WINCE_FILE_ATTRIBUTE_READONLY;
  else
    next |= WINCE_FILE_ATTRIBUTE_READONLY;
  if (next == attrs) {
    free(wide);
    return 0;
  }
  BOOL ok = SetFileAttributesW(wide, next);
  free(wide);
  return ok ? 0 : __wince_set_errno_from_last_error();
}

int chmod(const char *path, mode_t mode) {
  char *resolved = __wince_resolve_path(path);
  if (resolved == NULL)
    return -1;
  int rc = chmod_resolved(resolved, mode);
  free(resolved);
  return rc;
}

int fchmodat(int dirfd, const char *path, mode_t mode, int flags) {
  (void)flags;
  char *resolved = __wince_resolve_at(dirfd, path);
  if (resolved == NULL)
    return -1;
  int rc = chmod_resolved(resolved, mode);
  free(resolved);
  return rc;
}

int fchmod(int fd, mode_t mode) {
  const char *path = __wince_fd_path(fd);
  if (path == NULL) {
    errno = __wince_fd_kind(fd) == WINCE_FD_FREE ? EBADF : EINVAL;
    return -1;
  }
  return chmod_resolved(path, mode);
}

mode_t umask(mode_t mask) {
  (void)mask;
  return 022; /* reported, not applied: there are no mode bits */
}

int truncate(const char *path, off_t length) {
  if (length < 0) {
    errno = EINVAL;
    return -1;
  }
  int fd = open(path, O_WRONLY);
  if (fd < 0)
    return -1;
  int rc = ftruncate(fd, length);
  int saved = errno;
  close(fd);
  errno = saved;
  return rc;
}

int ftruncate(int fd, off_t length) {
  if (length < 0) {
    errno = EINVAL;
    return -1;
  }
  HANDLE h = __wince_fd_handle(fd);
  if (h == NULL) {
    errno = __wince_fd_kind(fd) == WINCE_FD_FREE ? EBADF : EINVAL;
    return -1;
  }
  /* Preserve the file offset, as POSIX requires. */
  int32_t cur_high = 0;
  DWORD cur_low = SetFilePointer(h, 0, &cur_high, WINCE_FILE_CURRENT);
  int32_t high = (int32_t)(length >> 32);
  DWORD low = SetFilePointer(h, (int32_t)length, &high, WINCE_FILE_BEGIN);
  if (low == WINCE_INVALID_SET_FILE_POINTER && GetLastError() != 0)
    return __wince_set_errno_from_last_error();
  BOOL ok = SetEndOfFile(h);
  int saved = ok ? 0 : (int)GetLastError();
  SetFilePointer(h, (int32_t)cur_low, &cur_high, WINCE_FILE_BEGIN);
  if (!ok) {
    errno = __wince_errno_from_win32((DWORD)saved);
    return -1;
  }
  return 0;
}

int fsync(int fd) {
  HANDLE h = __wince_fd_handle(fd);
  if (h == NULL) {
    if (__wince_fd_kind(fd) == WINCE_FD_DIR)
      return 0; /* nothing buffered for a path-backed directory */
    errno = __wince_fd_kind(fd) == WINCE_FD_FREE ? EBADF : EINVAL;
    return -1;
  }
  return FlushFileBuffers(h) ? 0 : __wince_set_errno_from_last_error();
}

int fdatasync(int fd) { return fsync(fd); }

/* --- directory enumeration (snapshot) --- */

struct __dirstream {
  int fd; /* owned directory fd, or -1 after fdopendir detach */
  char *path; /* resolved directory path, for rewinddir */
  struct dirent *entries;
  size_t count;
  size_t cap;
  size_t pos;
  struct dirent current;
};

static int dir_snapshot(DIR *dir) {
  dir->count = 0;
  dir->pos = 0;
  /* Pattern: "<dir>\*" ("\\*" for the root). */
  char pattern[1024];
  size_t plen = strlen(dir->path);
  if (plen + 3 > sizeof(pattern)) {
    errno = ENAMETOOLONG;
    return -1;
  }
  memcpy(pattern, dir->path, plen);
  if (plen == 1 && pattern[0] == '/')
    memcpy(pattern + plen, "*", 2);
  else
    memcpy(pattern + plen, "/*", 3);

  uint16_t *wide = __wince_resolved_to_utf16(pattern);
  if (wide == NULL)
    return -1;
  WINCE_FIND_DATA data;
  HANDLE find = FindFirstFileW(wide, &data);
  free(wide);
  if (find == WINCE_INVALID_HANDLE_VALUE) {
    DWORD err = GetLastError();
    if (err == WINCE_ERROR_FILE_NOT_FOUND ||
        err == WINCE_ERROR_NO_MORE_FILES)
      return 0; /* empty directory */
    errno = __wince_errno_from_win32(err);
    return -1;
  }
  for (;;) {
    /* file_name is bounded by the struct; force termination. */
    data.file_name[259] = 0;
    char name[768];
    __wince_utf16_to_utf8(name, sizeof(name), data.file_name);
    if (strcmp(name, ".") != 0 && strcmp(name, "..") != 0 &&
        name[0] != '\0') {
      if (dir->count == dir->cap) {
        size_t ncap = dir->cap != 0 ? dir->cap * 2 : 16;
        struct dirent *fresh =
            (struct dirent *)realloc(dir->entries,
                                     ncap * sizeof(struct dirent));
        if (fresh == NULL) {
          FindClose(find);
          errno = ENOMEM;
          return -1;
        }
        dir->entries = fresh;
        dir->cap = ncap;
      }
      struct dirent *e = &dir->entries[dir->count++];
      memset(e, 0, sizeof(*e));
      e->d_type = (data.file_attributes &
                   WINCE_FILE_ATTRIBUTE_DIRECTORY)
                      ? DT_DIR
                      : DT_REG;
      size_t nlen = strlen(name);
      if (nlen >= sizeof(e->d_name))
        nlen = sizeof(e->d_name) - 1;
      memcpy(e->d_name, name, nlen);
      e->d_name[nlen] = '\0';
    }
    if (!FindNextFileW(find, &data))
      break;
  }
  FindClose(find);
  return 0;
}

static DIR *dir_from_resolved(char *resolved, int owned_fd) {
  struct stat st;
  if (stat_resolved(resolved, &st) != 0)
    return NULL;
  if (!S_ISDIR(st.st_mode)) {
    errno = ENOTDIR;
    return NULL;
  }
  DIR *dir = (DIR *)calloc(1, sizeof(DIR));
  if (dir == NULL) {
    errno = ENOMEM;
    return NULL;
  }
  dir->fd = owned_fd;
  dir->path = resolved;
  if (dir_snapshot(dir) != 0) {
    int saved = errno;
    free(dir->entries);
    free(dir);
    errno = saved;
    return NULL;
  }
  return dir;
}

DIR *opendir(const char *name) {
  char *resolved = __wince_resolve_path(name);
  if (resolved == NULL)
    return NULL;
  int fd = __wince_open_dir_fd(resolved);
  if (fd < 0) {
    free(resolved);
    return NULL;
  }
  DIR *dir = dir_from_resolved(resolved, fd);
  if (dir == NULL) {
    int saved = errno;
    close(fd);
    free(resolved);
    errno = saved;
    return NULL;
  }
  return dir;
}

DIR *fdopendir(int fd) {
  char *resolved = NULL;
  if (__wince_fd_detach_dir(fd, &resolved) != 0)
    return NULL;
  DIR *dir = dir_from_resolved(resolved, -1);
  if (dir == NULL) {
    int saved = errno;
    free(resolved);
    errno = saved;
    return NULL;
  }
  /* Keep a directory fd so dirfd() works and closedir closes it,
   * matching the POSIX ownership contract. */
  dir->fd = __wince_open_dir_fd(dir->path);
  return dir;
}

struct dirent *readdir(DIR *dirp) {
  if (dirp == NULL) {
    errno = EBADF;
    return NULL;
  }
  if (dirp->pos >= dirp->count)
    return NULL; /* EOF: errno untouched, per POSIX */
  dirp->current = dirp->entries[dirp->pos++];
  return &dirp->current;
}

int closedir(DIR *dirp) {
  if (dirp == NULL) {
    errno = EBADF;
    return -1;
  }
  if (dirp->fd >= 0)
    close(dirp->fd);
  free(dirp->entries);
  free(dirp->path);
  free(dirp);
  return 0;
}

void rewinddir(DIR *dirp) {
  if (dirp == NULL)
    return;
  dir_snapshot(dirp); /* on failure the snapshot is empty; errno set */
}

int dirfd(DIR *dirp) {
  if (dirp == NULL || dirp->fd < 0) {
    errno = EINVAL;
    return -1;
  }
  return dirp->fd;
}

/* --- times --- */

static int set_times_handle(HANDLE h, const struct timespec times[2]) {
  WINCE_FILETIME cur_access, cur_write;
  int have_cur = GetFileTime(h, NULL, &cur_access, &cur_write) != 0;
  WINCE_FILETIME access_ft, write_ft;
  const WINCE_FILETIME *access_p = NULL, *write_p = NULL;
  struct timespec now;
  int have_now = 0;
  for (int i = 0; i < 2; ++i) {
    WINCE_FILETIME *dst = i == 0 ? &access_ft : &write_ft;
    const WINCE_FILETIME **pp = i == 0 ? &access_p : &write_p;
    if (times == NULL || times[i].tv_nsec == UTIME_NOW) {
      if (!have_now) {
        clock_gettime(CLOCK_REALTIME, &now);
        have_now = 1;
      }
      *dst = timespec_to_filetime(now);
      *pp = dst;
    } else if (times[i].tv_nsec == UTIME_OMIT) {
      if (have_cur) {
        *dst = i == 0 ? cur_access : cur_write;
        *pp = dst;
      } /* else leave NULL: the OS keeps the current value */
    } else {
      if (times[i].tv_nsec < 0 || times[i].tv_nsec >= 1000000000L) {
        errno = EINVAL;
        return -1;
      }
      *dst = timespec_to_filetime(times[i]);
      *pp = dst;
    }
  }
  return SetFileTime(h, NULL, access_p, write_p)
             ? 0
             : __wince_set_errno_from_last_error();
}

int futimens(int fd, const struct timespec times[2]) {
  HANDLE h = __wince_fd_handle(fd);
  if (h != NULL)
    return set_times_handle(h, times);
  const char *path = __wince_fd_path(fd);
  if (path == NULL) {
    errno = __wince_fd_kind(fd) == WINCE_FD_FREE ? EBADF : EINVAL;
    return -1;
  }
  return utimensat(AT_FDCWD, path, times, 0);
}

int utimensat(int dirfd, const char *path, const struct timespec times[2],
              int flags) {
  (void)flags;
  char *resolved = __wince_resolve_at(dirfd, path);
  if (resolved == NULL)
    return -1;
  uint16_t *wide = __wince_resolved_to_utf16(resolved);
  free(resolved);
  if (wide == NULL)
    return -1;
  HANDLE h = CreateFileW(wide, WINCE_GENERIC_READ | WINCE_GENERIC_WRITE,
                         WINCE_FILE_SHARE_RW,
                         NULL, WINCE_OPEN_EXISTING,
                         WINCE_FILE_ATTRIBUTE_NORMAL, NULL);
  free(wide);
  if (h == WINCE_INVALID_HANDLE_VALUE)
    return __wince_set_errno_from_last_error();
  int rc = set_times_handle(h, times);
  int saved = errno;
  CloseHandle(h);
  errno = saved;
  return rc;
}

int futimes(int fd, const struct timeval times[2]) {
  if (times == NULL)
    return futimens(fd, NULL);
  struct timespec ts[2];
  for (int i = 0; i < 2; ++i) {
    ts[i].tv_sec = times[i].tv_sec;
    ts[i].tv_nsec = times[i].tv_usec * 1000L;
  }
  return futimens(fd, ts);
}

int utimes(const char *path, const struct timeval times[2]) {
  if (times == NULL)
    return utimensat(AT_FDCWD, path, NULL, 0);
  struct timespec ts[2];
  for (int i = 0; i < 2; ++i) {
    ts[i].tv_sec = times[i].tv_sec;
    ts[i].tv_nsec = times[i].tv_usec * 1000L;
  }
  return utimensat(AT_FDCWD, path, ts, 0);
}

/* --- statvfs --- */

static int statvfs_resolved(const char *resolved, struct statvfs *buf) {
  /* GetDiskFreeSpaceExW wants a directory; walk up from a file. */
  char dir[1024];
  size_t len = strlen(resolved);
  if (len + 1 > sizeof(dir)) {
    errno = ENAMETOOLONG;
    return -1;
  }
  memcpy(dir, resolved, len + 1);
  for (;;) {
    struct stat st;
    if (stat_resolved(dir, &st) != 0)
      return -1;
    if (S_ISDIR(st.st_mode))
      break;
    char *slash = strrchr(dir, '/');
    if (slash == NULL || slash == dir) {
      strcpy(dir, "/");
    } else {
      *slash = '\0';
    }
  }
  uint16_t *wide = __wince_resolved_to_utf16(dir);
  if (wide == NULL)
    return -1;
  uint64_t free_avail = 0, total = 0, total_free = 0;
  BOOL ok = GetDiskFreeSpaceExW(wide, &free_avail, &total, &total_free);
  free(wide);
  if (!ok)
    return __wince_set_errno_from_last_error();
  memset(buf, 0, sizeof(*buf));
  buf->f_bsize = 1;
  buf->f_frsize = 1;
  buf->f_blocks = total;
  buf->f_bfree = total_free;
  buf->f_bavail = free_avail;
  buf->f_namemax = 255;
  return 0;
}

int statvfs(const char *path, struct statvfs *buf) {
  if (buf == NULL) {
    errno = EFAULT;
    return -1;
  }
  char *resolved = __wince_resolve_path(path);
  if (resolved == NULL)
    return -1;
  int rc = statvfs_resolved(resolved, buf);
  free(resolved);
  return rc;
}

int fstatvfs(int fd, struct statvfs *buf) {
  if (buf == NULL) {
    errno = EFAULT;
    return -1;
  }
  const char *path = __wince_fd_path(fd);
  if (path == NULL) {
    errno = __wince_fd_kind(fd) == WINCE_FD_FREE ? EBADF : EINVAL;
    return -1;
  }
  return statvfs_resolved(path, buf);
}

/* --- links: none on this filesystem, said plainly --- */

int link(const char *oldpath, const char *newpath) {
  (void)oldpath;
  (void)newpath;
  errno = ENOSYS;
  return -1;
}

int symlink(const char *target, const char *linkpath) {
  (void)target;
  (void)linkpath;
  errno = ENOSYS;
  return -1;
}

ssize_t readlink(const char *path, char *buf, size_t bufsiz) {
  (void)buf;
  (void)bufsiz;
  struct stat st;
  if (lstat(path, &st) != 0)
    return -1;
  errno = EINVAL; /* exists, but is not a symlink (none exist) */
  return -1;
}

/* --- misc POSIX --- */

char *realpath(const char *path, char *resolved_path) {
  if (__wince_validate_components(path) != 0)
    return NULL;
  char *resolved = __wince_resolve_path(path);
  if (resolved == NULL)
    return NULL;
  struct stat st;
  if (stat_resolved(resolved, &st) != 0) {
    int saved = errno;
    free(resolved);
    errno = saved;
    return NULL;
  }
  if (resolved_path == NULL)
    return resolved;
  if (strlen(resolved) + 1 > PATH_MAX) {
    free(resolved);
    errno = ENAMETOOLONG;
    return NULL;
  }
  strcpy(resolved_path, resolved);
  free(resolved);
  return resolved_path;
}

long pathconf(const char *path, int name) {
  (void)path;
  switch (name) {
  case _PC_PATH_MAX:
    return PATH_MAX;
  case _PC_NAME_MAX:
    return 255;
  default:
    errno = EINVAL;
    return -1;
  }
}

long fpathconf(int fd, int name) {
  (void)fd;
  return pathconf(NULL, name);
}

long sysconf(int name) {
  switch (name) {
  case _SC_PAGESIZE:
    return 4096;
  case _SC_OPEN_MAX:
    return 1024; /* fd table size: src/file.c MAX_FDS, limits.h OPEN_MAX */
  case _SC_IOV_MAX:
    return 1024; /* limits.h IOV_MAX */
  case _SC_CLK_TCK:
    return 1000;
  default:
    errno = EINVAL;
    return -1;
  }
}

int getpagesize(void) { return 4096; }

int getdtablesize(void) { return 1024; /* == OPEN_MAX */ }

pid_t getpid(void) {
  /* No GetCurrentProcessId on this device; a stable nonzero value
   * is more useful than failure for temp-name generation, but it
   * does not distinguish processes.  Documented in design/posix.md. */
  return 1;
}

/* No owners on WinCE (see <unistd.h>): uid/gid are 0 and chown to
 * 0 or -1 is a successful no-op, so ownership-preserving code
 * (SQLite's fchown after creating a file) works unchanged. */
uid_t getuid(void) { return 0; }
uid_t geteuid(void) { return 0; }
gid_t getgid(void) { return 0; }
gid_t getegid(void) { return 0; }

static int chown_common(uid_t owner, gid_t group) {
  if ((owner == (uid_t)-1 || owner == 0) &&
      (group == (gid_t)-1 || group == 0))
    return 0;
  errno = EPERM;
  return -1;
}
int chown(const char *path, uid_t owner, gid_t group) {
  struct stat st;
  if (stat(path, &st) != 0)
    return -1;
  return chown_common(owner, group);
}
int lchown(const char *path, uid_t owner, gid_t group) {
  return chown(path, owner, group); /* no symlinks */
}
int fchown(int fd, uid_t owner, gid_t group) {
  struct stat st;
  if (fstat(fd, &st) != 0)
    return -1;
  return chown_common(owner, group);
}

int faccessat(int dirfd, const char *path, int mode, int flags) {
  (void)flags;
  char *resolved = __wince_resolve_at(dirfd, path);
  if (resolved == NULL)
    return -1;
  int rc = access(resolved, mode);
  int saved = errno;
  free(resolved);
  errno = saved;
  return rc;
}

int unlinkat(int dirfd, const char *path, int flags) {
  char *resolved = __wince_resolve_at(dirfd, path);
  if (resolved == NULL)
    return -1;
  int rc = (flags & AT_REMOVEDIR) ? rmdir_resolved(resolved)
                                  : unlink(resolved);
  int saved = errno;
  free(resolved);
  errno = saved;
  return rc;
}

int renameat(int olddirfd, const char *oldpath, int newdirfd,
             const char *newpath) {
  char *old_resolved = __wince_resolve_at(olddirfd, oldpath);
  if (old_resolved == NULL)
    return -1;
  char *new_resolved = __wince_resolve_at(newdirfd, newpath);
  if (new_resolved == NULL) {
    int saved = errno;
    free(old_resolved);
    errno = saved;
    return -1;
  }
  int rc = rename(old_resolved, new_resolved);
  int saved = errno;
  free(old_resolved);
  free(new_resolved);
  errno = saved;
  return rc;
}

/* --- mmap: VirtualAlloc copy, writeback on msync/munmap --- */

#define MAX_MAPPINGS 64

struct mapping {
  int used;
  void *alloc_base; /* VirtualAlloc base (page aligned) */
  size_t alloc_len;
  char *base; /* mapping start (alloc_base + page offset) */
  size_t len;
  int shared_file; /* MAP_SHARED over a file: write back */
  char *path;      /* resolved file path for writeback */
  off_t file_offset;
  uint64_t writeback_len; /* min(len, file size at mmap time) */
  int prot;
};

static struct mapping mappings[MAX_MAPPINGS];

static DWORD page_protect(int prot) {
  if (prot & PROT_EXEC)
    return WINCE_PAGE_EXECUTE_READWRITE;
  if (prot & PROT_WRITE)
    return WINCE_PAGE_READWRITE;
  if (prot & PROT_READ)
    return WINCE_PAGE_READONLY;
  return WINCE_PAGE_NOACCESS;
}

static int mapping_writeback(struct mapping *m, const char *from,
                             size_t length, off_t file_off) {
  if (!m->shared_file || length == 0)
    return 0;
  int fd = open(m->path, O_WRONLY);
  if (fd < 0)
    return -1;
  int rc = 0;
  if (lseek(fd, file_off, SEEK_SET) < 0)
    rc = -1;
  size_t done = 0;
  while (rc == 0 && done < length) {
    ssize_t put = write(fd, from + done, length - done);
    if (put <= 0) {
      rc = -1;
      break;
    }
    done += (size_t)put;
  }
  if (rc == 0 && fsync(fd) != 0)
    rc = -1;
  int saved = errno;
  close(fd);
  errno = saved;
  return rc;
}

void *mmap(void *addr, size_t length, int prot, int flags, int fd,
           off_t offset) {
  if (length == 0 || offset < 0) {
    errno = EINVAL;
    return MAP_FAILED;
  }
  if (!(flags & (MAP_SHARED | MAP_PRIVATE))) {
    errno = EINVAL;
    return MAP_FAILED;
  }
  int anonymous = (flags & MAP_ANONYMOUS) != 0;
  const char *path = NULL;
  uint64_t file_size = 0;
  if (!anonymous) {
    if (__wince_fd_kind(fd) != WINCE_FD_FILE) {
      errno = EBADF;
      return MAP_FAILED;
    }
    path = __wince_fd_path(fd);
    struct stat st;
    if (fstat(fd, &st) != 0)
      return MAP_FAILED;
    file_size = st.st_size > 0 ? (uint64_t)st.st_size : 0;
  }

  size_t page = 4096;
  size_t alloc_len = (length + page - 1) & ~(page - 1);
  /* Always allocate writable first so file bytes can be copied in,
   * then tighten to the requested protection. */
  void *base = VirtualAlloc((flags & MAP_FIXED) ? addr : addr, alloc_len,
                            WINCE_MEM_COMMIT | WINCE_MEM_RESERVE,
                            WINCE_PAGE_READWRITE);
  if (base == NULL && addr != NULL && !(flags & MAP_FIXED))
    base = VirtualAlloc(NULL, alloc_len,
                        WINCE_MEM_COMMIT | WINCE_MEM_RESERVE,
                        WINCE_PAGE_READWRITE);
  if (base == NULL) {
    errno = ENOMEM;
    return MAP_FAILED;
  }
  if ((flags & MAP_FIXED) && base != addr) {
    VirtualFree(base, 0, WINCE_MEM_RELEASE);
    errno = ENOMEM;
    return MAP_FAILED;
  }

  if (!anonymous && (uint64_t)offset < file_size) {
    uint64_t avail = file_size - (uint64_t)offset;
    size_t to_read = avail < length ? (size_t)avail : length;
    off_t saved_pos = lseek(fd, 0, SEEK_CUR);
    if (lseek(fd, offset, SEEK_SET) < 0 ||
        read(fd, base, to_read) < 0) {
      int saved = errno;
      if (saved_pos >= 0)
        lseek(fd, saved_pos, SEEK_SET);
      VirtualFree(base, 0, WINCE_MEM_RELEASE);
      errno = saved;
      return MAP_FAILED;
    }
    if (saved_pos >= 0)
      lseek(fd, saved_pos, SEEK_SET);
  }

  if (page_protect(prot) != WINCE_PAGE_READWRITE) {
    DWORD old = 0;
    VirtualProtect(base, alloc_len, page_protect(prot), &old);
  }

  for (int i = 0; i < MAX_MAPPINGS; ++i) {
    if (!mappings[i].used) {
      struct mapping *m = &mappings[i];
      memset(m, 0, sizeof(*m));
      m->used = 1;
      m->alloc_base = base;
      m->alloc_len = alloc_len;
      m->base = (char *)base;
      m->len = length;
      m->prot = prot;
      m->shared_file = !anonymous && (flags & MAP_SHARED) != 0;
      m->file_offset = offset;
      if (path != NULL) {
        m->path = strdup(path);
        uint64_t avail =
            (uint64_t)offset < file_size ? file_size - (uint64_t)offset
                                         : 0;
        m->writeback_len = avail < length ? avail : length;
      }
      return base;
    }
  }
  VirtualFree(base, 0, WINCE_MEM_RELEASE);
  errno = ENOMEM;
  return MAP_FAILED;
}

static struct mapping *find_mapping(const char *addr) {
  for (int i = 0; i < MAX_MAPPINGS; ++i) {
    struct mapping *m = &mappings[i];
    if (m->used && addr >= m->base && addr < m->base + m->len)
      return m;
  }
  return NULL;
}

int msync(void *addr, size_t length, int flags) {
  (void)flags;
  struct mapping *m = find_mapping((const char *)addr);
  if (m == NULL) {
    errno = ENOMEM;
    return -1;
  }
  size_t start = (size_t)((char *)addr - m->base);
  size_t avail = m->len - start;
  size_t n = length < avail ? length : avail;
  if ((uint64_t)start >= m->writeback_len)
    return 0;
  if ((uint64_t)(start + n) > m->writeback_len)
    n = (size_t)(m->writeback_len - start);
  return mapping_writeback(m, (char *)addr, n,
                           m->file_offset + (off_t)start);
}

int munmap(void *addr, size_t length) {
  if (addr == NULL || length == 0) {
    errno = EINVAL;
    return -1;
  }
  char *start = (char *)addr;
  char *end = start + length;
  int rc = 0;
  /* Walk entries overlapping [start,end); split or drop them.
   * VirtualFree happens when no entry references the allocation. */
  for (int i = 0; i < MAX_MAPPINGS; ++i) {
    struct mapping *m = &mappings[i];
    if (!m->used)
      continue;
    char *mstart = m->base;
    char *mend = m->base + m->len;
    if (end <= mstart || start >= mend)
      continue;
    char *cut_start = start > mstart ? start : mstart;
    char *cut_end = end < mend ? end : mend;
    if (m->shared_file) {
      size_t off = (size_t)(cut_start - mstart);
      size_t n = (size_t)(cut_end - cut_start);
      if ((uint64_t)off < m->writeback_len) {
        if ((uint64_t)(off + n) > m->writeback_len)
          n = (size_t)(m->writeback_len - off);
        if (mapping_writeback(m, cut_start, n,
                              m->file_offset + (off_t)off) != 0)
          rc = -1;
      }
    }
    if (cut_start == mstart && cut_end == mend) {
      void *alloc = m->alloc_base;
      free(m->path);
      memset(m, 0, sizeof(*m));
      int still_used = 0;
      for (int j = 0; j < MAX_MAPPINGS; ++j)
        if (mappings[j].used && mappings[j].alloc_base == alloc)
          still_used = 1;
      if (!still_used)
        VirtualFree(alloc, 0, WINCE_MEM_RELEASE);
    } else if (cut_start == mstart) {
      size_t delta = (size_t)(cut_end - mstart);
      m->base = cut_end;
      m->len -= delta;
      m->file_offset += (off_t)delta;
      m->writeback_len =
          m->writeback_len > delta ? m->writeback_len - delta : 0;
    } else if (cut_end == mend) {
      m->len = (size_t)(cut_start - mstart);
      if (m->writeback_len > m->len)
        m->writeback_len = m->len;
    } else {
      /* Interior cut: shrink this entry to the head and add a tail
       * entry sharing the allocation. */
      struct mapping tail = *m;
      tail.base = cut_end;
      tail.len = (size_t)(mend - cut_end);
      size_t delta = (size_t)(cut_end - mstart);
      tail.file_offset += (off_t)delta;
      tail.writeback_len =
          m->writeback_len > delta ? m->writeback_len - delta : 0;
      tail.path = m->path != NULL ? strdup(m->path) : NULL;
      m->len = (size_t)(cut_start - mstart);
      if (m->writeback_len > m->len)
        m->writeback_len = m->len;
      int placed = 0;
      for (int j = 0; j < MAX_MAPPINGS; ++j) {
        if (!mappings[j].used) {
          mappings[j] = tail;
          placed = 1;
          break;
        }
      }
      if (!placed) {
        free(tail.path);
        errno = ENOMEM;
        rc = -1;
      }
    }
  }
  return rc;
}

int mprotect(void *addr, size_t length, int prot) {
  struct mapping *m = find_mapping((const char *)addr);
  if (m == NULL) {
    errno = ENOMEM;
    return -1;
  }
  DWORD old = 0;
  if (!VirtualProtect(addr, length, page_protect(prot), &old))
    return __wince_set_errno_from_last_error();
  m->prot = prot;
  return 0;
}

int madvise(void *addr, size_t length, int advice) {
  (void)addr;
  (void)length;
  (void)advice;
  return 0; /* advice accepted and ignored */
}

/* --- dlopen over LoadLibraryW/GetProcAddress --- */

struct dl_handle {
  HMODULE module;
  int is_main;
};

static _Thread_local char dl_error_buf[256];
static _Thread_local int dl_error_set;

static void dl_set_error(const char *what, const char *name) {
  /* Small formatter: "<what>: <name> (error <code>)" */
  char *w = dl_error_buf;
  char *end = dl_error_buf + sizeof(dl_error_buf) - 1;
  const char *parts[3] = {what, ": ", name != NULL ? name : "(null)"};
  for (int i = 0; i < 3; ++i)
    for (const char *p = parts[i]; *p != '\0' && w < end; ++p)
      *w++ = *p;
  *w = '\0';
  dl_error_set = 1;
}

void *dlopen(const char *filename, int flags) {
  (void)flags; /* eager, process-wide binding; see dlfcn.h */
  HMODULE module;
  if (filename == NULL) {
    module = GetModuleHandleW(NULL);
    if (module == NULL) {
      dl_set_error("dlopen main module failed", NULL);
      return NULL;
    }
  } else if (strchr(filename, '/') != NULL ||
             strchr(filename, '\\') != NULL) {
    uint16_t *wide = __wince_path_to_utf16(filename);
    if (wide == NULL) {
      dl_set_error("dlopen path conversion failed", filename);
      return NULL;
    }
    module = LoadLibraryW(wide);
    free(wide);
    if (module == NULL) {
      dl_set_error("dlopen failed", filename);
      return NULL;
    }
  } else {
    /* Bare module name: UTF-8 -> UTF-16, system search. */
    size_t units = __wince_utf8_to_utf16_len(filename);
    uint16_t *wide = (uint16_t *)malloc((units + 1) * sizeof(uint16_t));
    if (wide == NULL) {
      dl_set_error("dlopen out of memory", filename);
      return NULL;
    }
    __wince_utf8_to_utf16(wide, units + 1, filename);
    module = LoadLibraryW(wide);
    free(wide);
    if (module == NULL) {
      dl_set_error("dlopen failed", filename);
      return NULL;
    }
  }
  struct dl_handle *h =
      (struct dl_handle *)malloc(sizeof(struct dl_handle));
  if (h == NULL) {
    if (filename != NULL)
      FreeLibrary(module);
    dl_set_error("dlopen out of memory", filename);
    return NULL;
  }
  h->module = module;
  h->is_main = filename == NULL;
  dl_error_set = 0;
  return h;
}

void *dlsym(void *handle, const char *symbol) {
  if (symbol == NULL) {
    dl_set_error("dlsym NULL symbol", NULL);
    return NULL;
  }
  HMODULE module;
  if (handle == RTLD_DEFAULT) {
    /* Only coredll is searched (documented in dlfcn.h). */
    static const uint16_t coredll[] = {'c', 'o', 'r', 'e', 'd', 'l',
                                       'l', '.', 'd', 'l', 'l', 0};
    module = GetModuleHandleW(coredll);
    if (module == NULL) {
      dl_set_error("dlsym: coredll not loaded", symbol);
      return NULL;
    }
  } else if (handle == RTLD_NEXT) {
    dl_set_error("dlsym RTLD_NEXT unsupported", symbol);
    return NULL;
  } else {
    module = ((struct dl_handle *)handle)->module;
  }

  void *addr;
  if (symbol[0] == '#' && symbol[1] != '\0') {
    /* Ordinal form "#<n>": the reliable way to reach coredll. */
    long ordinal = 0;
    for (const char *p = symbol + 1; *p != '\0'; ++p) {
      if (*p < '0' || *p > '9') {
        dl_set_error("dlsym bad ordinal", symbol);
        return NULL;
      }
      ordinal = ordinal * 10 + (*p - '0');
    }
    addr = GetProcAddressW(module,
                           (const WCHAR *)(uintptr_t)ordinal);
  } else {
    addr = GetProcAddressA(module, symbol);
  }
  if (addr == NULL) {
    dl_set_error("dlsym failed", symbol);
    return NULL;
  }
  dl_error_set = 0;
  return addr;
}

int dlclose(void *handle) {
  if (handle == NULL || handle == RTLD_DEFAULT ||
      handle == RTLD_NEXT) {
    dl_set_error("dlclose bad handle", NULL);
    return -1;
  }
  struct dl_handle *h = (struct dl_handle *)handle;
  int rc = 0;
  if (!h->is_main && !FreeLibrary(h->module)) {
    dl_set_error("dlclose failed", NULL);
    rc = -1;
  }
  free(h);
  return rc;
}

char *dlerror(void) {
  if (!dl_error_set)
    return NULL;
  dl_error_set = 0;
  return dl_error_buf;
}

/* --- sys/ioctl.h (see the header for the supported requests) --- */

#include <stdarg.h>
#include <sys/ioctl.h>

/* Weak hook into src/socket.c for FIONREAD on a socket fd, so
 * programs that never open a socket do not pull in ws2.  A socket
 * fd can only exist when socket.o is linked. */
extern int __wince_socket_fionread(WINCE_SOCKET sock, int *bytes_out)
    __attribute__((weak));

int ioctl(int fd, unsigned long request, ...) {
  va_list ap;
  va_start(ap, request);
  void *arg = va_arg(ap, void *);
  va_end(ap);
  int kind = __wince_fd_kind(fd);
  if (kind == WINCE_FD_FREE) {
    errno = EBADF;
    return -1;
  }
  switch (request) {
  case FIONBIO: {
    if (arg == NULL) {
      errno = EINVAL;
      return -1;
    }
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0)
      return -1;
    if (*(const int *)arg)
      flags |= O_NONBLOCK;
    else
      flags &= ~O_NONBLOCK;
    return fcntl(fd, F_SETFL, flags);
  }
  case FIONREAD: {
    if (arg == NULL) {
      errno = EINVAL;
      return -1;
    }
    if (kind == WINCE_FD_SOCKET) {
      WINCE_SOCKET sock;
      if (__wince_fd_socket(fd, &sock) != 0 ||
          __wince_socket_fionread == NULL) {
        errno = ENOSYS;
        return -1;
      }
      return __wince_socket_fionread(sock, (int *)arg);
    }
    if (kind == WINCE_FD_FILE) {
      struct stat st;
      off_t pos = lseek(fd, 0, SEEK_CUR);
      if (pos < 0 || fstat(fd, &st) != 0)
        return -1;
      long long avail = (long long)st.st_size - (long long)pos;
      *(int *)arg = avail > 0 ? (int)avail : 0;
      return 0;
    }
    *(int *)arg = 0;
    return 0;
  }
  case TIOCGWINSZ:
    errno = ENOTTY; /* no terminal on this device */
    return -1;
  default:
    errno = ENOSYS;
    return -1;
  }
}

/* --- sys/wait.h: no child processes are spawned or tracked --- */

#include <sys/wait.h>

pid_t waitpid(pid_t pid, int *status, int options) {
  (void)pid;
  (void)status;
  (void)options;
  errno = ECHILD;
  return -1;
}
pid_t wait(int *status) { return waitpid(-1, status, 0); }

/* --- direct.h / process.h MSVC CRT names (design/msvc.md) --- */

int _mkdir(const char *path) { return mkdir(path, 0777); }
int _rmdir(const char *path) { return rmdir(path); }
char *_getcwd(char *buf, int maxlen) {
  return getcwd(buf, maxlen > 0 ? (size_t)maxlen : 0);
}
int _chdir(const char *path) { return chdir(path); }

/* WinCE has no drive letters.  _getdrive reports 0 ("no current
 * drive" is not an MSVC value, but inventing C: would be worse);
 * _chdrive always fails.  Documented in direct.h. */
int _getdrive(void) { return 0; }
int _chdrive(int drive) {
  (void)drive;
  errno = EINVAL;
  return -1;
}

int _getpid(void) { return (int)getpid(); }

/* _stat/_fstat with our struct stat layout (sys/stat.h).  This is
 * NOT the MSVC struct _stat layout; code that includes <sys/stat.h>
 * and uses _stat gets a consistent pair, code expecting the MSVC
 * layout must not use these.  See design/msvc.md. */
int _stat(const char *path, struct stat *buf) { return stat(path, buf); }
int _fstat(int fd, struct stat *buf) { return fstat(fd, buf); }
