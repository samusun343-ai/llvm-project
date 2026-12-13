/*===-- sys/stat.h - WinCE minimal libc (Phase 2c) ----------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * stat over GetFileAttributesW / GetFileInformationByHandle /
 * FindFirstFileW (src/posix.c).  WinCE has no POSIX permission bits,
 * owners or symlinks: st_mode carries the file type plus 0755 for
 * directories, 0644 for files, 0444 when the read-only attribute is
 * set; chmod/fchmod only toggle that attribute.  st_uid/st_gid are 0,
 * st_nlink is 1 unless the device reports otherwise, and lstat is
 * identical to stat (no symlinks to not follow).
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_SYS_STAT_H
#define _WINCE_LIBCMIN_SYS_STAT_H

#include <sys/types.h>
#include <time.h>

/* Layout matches LLVM libc's struct stat exactly: libc++ is
 * built against these headers but linked into LLVM-libc samples,
 * so any divergence corrupts filesystem status/file_size
 * (measured: ino_t 64 vs 32 bits shifted st_mode, probe46). */
struct stat {
  dev_t st_dev;
  ino_t st_ino;
  mode_t st_mode;
  nlink_t st_nlink;
  uid_t st_uid;
  gid_t st_gid;
  dev_t st_rdev;
  long long st_size;
  struct timespec st_atim;
  struct timespec st_mtim;
  struct timespec st_ctim;
  blksize_t st_blksize;
  blkcnt_t st_blocks;
};
#define st_atime st_atim.tv_sec
#define st_mtime st_mtim.tv_sec
#define st_ctime st_ctim.tv_sec

#define S_IFMT 0170000
#define S_IFSOCK 0140000
#define S_IFLNK 0120000
#define S_IFREG 0100000
#define S_IFBLK 0060000
#define S_IFDIR 0040000
#define S_IFCHR 0020000
#define S_IFIFO 0010000
#define S_ISUID 0004000
#define S_ISGID 0002000
#define S_ISVTX 0001000
#define S_IRWXU 00700
#define S_IRUSR 00400
#define S_IWUSR 00200
#define S_IXUSR 00100
#define S_IRWXG 00070
#define S_IRGRP 00040
#define S_IWGRP 00020
#define S_IXGRP 00010
#define S_IRWXO 00007
#define S_IROTH 00004
#define S_IWOTH 00002
#define S_IXOTH 00001

#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#define S_ISCHR(m) (((m) & S_IFMT) == S_IFCHR)
#define S_ISBLK(m) (((m) & S_IFMT) == S_IFBLK)
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#define S_ISFIFO(m) (((m) & S_IFMT) == S_IFIFO)
#define S_ISLNK(m) (((m) & S_IFMT) == S_IFLNK)
#define S_ISSOCK(m) (((m) & S_IFMT) == S_IFSOCK)

#define UTIME_NOW ((1L << 30) - 1L)
#define UTIME_OMIT ((1L << 30) - 2L)

#ifdef __cplusplus
extern "C" {
#endif

int stat(const char *path, struct stat *buf);
int lstat(const char *path, struct stat *buf);
int fstat(int fd, struct stat *buf);
/* MSVC CRT names, but with this header's struct stat layout --
 * NOT the MSVC struct _stat layout (design/msvc.md). */
int _stat(const char *path, struct stat *buf);
int _fstat(int fd, struct stat *buf);
int fstatat(int dirfd, const char *path, struct stat *buf, int flags);
int mkdir(const char *path, mode_t mode);
int mkdirat(int dirfd, const char *path, mode_t mode);
int chmod(const char *path, mode_t mode);
int fchmod(int fd, mode_t mode);
int fchmodat(int dirfd, const char *path, mode_t mode, int flags);
int utimensat(int dirfd, const char *path, const struct timespec times[2],
              int flags);
int futimens(int fd, const struct timespec times[2]);
mode_t umask(mode_t mask);

#ifdef __cplusplus
}
#endif
#endif
