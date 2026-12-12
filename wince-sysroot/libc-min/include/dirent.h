/*===-- dirent.h - WinCE minimal libc (Phase 2c) ------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Directory enumeration is a snapshot taken by opendir/fdopendir/
 * rewinddir (FindFirstFileW/FindNextFileW drained into memory):
 * entries created or removed afterwards are not reflected until
 * rewinddir.  "." and ".." are never returned.  Names are UTF-8.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_DIRENT_H
#define _WINCE_LIBCMIN_DIRENT_H

#include <sys/types.h>

#define DT_UNKNOWN 0
#define DT_FIFO 1
#define DT_CHR 2
#define DT_DIR 4
#define DT_BLK 6
#define DT_REG 8
#define DT_LNK 10
#define DT_SOCK 12

struct dirent {
  ino_t d_ino;
  unsigned char d_type;
  char d_name[256];
};

typedef struct __dirstream DIR;

#ifdef __cplusplus
extern "C" {
#endif

DIR *opendir(const char *name);
DIR *fdopendir(int fd);
struct dirent *readdir(DIR *dirp);
int closedir(DIR *dirp);
void rewinddir(DIR *dirp);
int dirfd(DIR *dirp);

#ifdef __cplusplus
}
#endif
#endif
