/*===-- file.c - fd table over WinCE file handles -----------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * POSIX fd layer: internal paths are UTF-8, converted to UTF-16 at the
 * CreateFileW boundary. WinCE has no current directory, so one is
 * emulated here (initially the executable's directory, set by crt0 via
 * __wince_libc_init). Relative paths join it; '/' becomes '\'.
 * ".." components are passed through for now (normalisation is Phase
 * 2c, with stat/dir); whether the OS resolves them is unmeasured.
 *
 * fd 0 reads EOF and fd 1/2 write to OutputDebugStringW by default
 * (WinCE has no stdio handles; GetStdHandle does not exist here).
 * __wince_stdio_set_file() redirects any of them to a real file, which
 * is the QEMU result-file mechanism.
 *
 * Phase 1c: this becomes LLVM libc's File backend + OSUtil/wince.
 *
 *===----------------------------------------------------------------------===*/

#include "libc_internal.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_FDS 64
#define MAX_PATH_UTF8 1024

enum fd_kind { FD_FREE = 0, FD_FILE, FD_DEBUG_OUT, FD_NULL_IN };

struct fd_entry {
  enum fd_kind kind;
  HANDLE handle;
  int append;
  int readable;
  int writable;
};

static struct fd_entry fd_table[MAX_FDS];
static char *cwd_utf8; /* always absolute, backslash-separated, no
                          trailing separator except root "\" */

void __wince_fd_init(const char *module_path_utf8) {
  for (int i = 0; i < MAX_FDS; ++i) {
    fd_table[i].kind = FD_FREE;
    fd_table[i].handle = NULL;
  }
  fd_table[0].kind = FD_NULL_IN;
  fd_table[0].readable = 1;
  fd_table[1].kind = FD_DEBUG_OUT;
  fd_table[1].writable = 1;
  fd_table[2].kind = FD_DEBUG_OUT;
  fd_table[2].writable = 1;

  free(cwd_utf8);
  cwd_utf8 = NULL;
  if (module_path_utf8 != NULL && module_path_utf8[0] != '\0') {
    const char *slash = strrchr(module_path_utf8, '\\');
    if (slash == NULL)
      slash = strrchr(module_path_utf8, '/');
    if (slash != NULL && slash != module_path_utf8) {
      size_t len = (size_t)(slash - module_path_utf8);
      cwd_utf8 = (char *)malloc(len + 1);
      if (cwd_utf8 != NULL) {
        memcpy(cwd_utf8, module_path_utf8, len);
        cwd_utf8[len] = '\0';
        for (size_t i = 0; i < len; ++i)
          if (cwd_utf8[i] == '/')
            cwd_utf8[i] = '\\';
      }
    }
  }
  if (cwd_utf8 == NULL)
    cwd_utf8 = strdup("\\");
}

void __wince_fd_fini(void) {
  for (int i = 0; i < MAX_FDS; ++i) {
    if (fd_table[i].kind == FD_FILE && fd_table[i].handle != NULL)
      CloseHandle(fd_table[i].handle);
    fd_table[i].kind = FD_FREE;
    fd_table[i].handle = NULL;
  }
}

uint16_t *__wince_path_to_utf16(const char *path_utf8) {
  if (path_utf8 == NULL || path_utf8[0] == '\0') {
    errno = ENOENT;
    return NULL;
  }
  char joined[MAX_PATH_UTF8];
  int absolute = (path_utf8[0] == '/' || path_utf8[0] == '\\');
  size_t pos = 0;
  if (!absolute) {
    const char *base = cwd_utf8 != NULL ? cwd_utf8 : "\\";
    size_t blen = strlen(base);
    if (blen + 1 + strlen(path_utf8) + 1 > sizeof(joined)) {
      errno = ENAMETOOLONG;
      return NULL;
    }
    memcpy(joined, base, blen);
    pos = blen;
    if (pos == 0 || joined[pos - 1] != '\\')
      joined[pos++] = '\\';
  }
  size_t plen = strlen(path_utf8);
  if (pos + plen + 1 > sizeof(joined)) {
    errno = ENAMETOOLONG;
    return NULL;
  }
  memcpy(joined + pos, path_utf8, plen + 1);
  for (size_t i = 0; joined[i] != '\0'; ++i)
    if (joined[i] == '/')
      joined[i] = '\\';

  size_t units = __wince_utf8_to_utf16_len(joined);
  uint16_t *wide = (uint16_t *)malloc((units + 1) * sizeof(uint16_t));
  if (wide == NULL) {
    errno = ENOMEM;
    return NULL;
  }
  __wince_utf8_to_utf16(wide, units + 1, joined);
  return wide;
}

static HANDLE open_handle(const char *path_utf8, int flags) {
  uint16_t *wide = __wince_path_to_utf16(path_utf8);
  if (wide == NULL)
    return WINCE_INVALID_HANDLE_VALUE;

  DWORD access = 0;
  switch (flags & O_ACCMODE) {
  case O_RDONLY:
    access = WINCE_GENERIC_READ;
    break;
  case O_WRONLY:
    access = WINCE_GENERIC_WRITE;
    break;
  default:
    access = WINCE_GENERIC_READ | WINCE_GENERIC_WRITE;
    break;
  }
  DWORD disposition;
  if (flags & O_CREAT)
    disposition = (flags & O_EXCL) ? WINCE_CREATE_NEW
                  : (flags & O_TRUNC) ? WINCE_CREATE_ALWAYS
                                      : WINCE_OPEN_ALWAYS;
  else
    disposition = (flags & O_TRUNC) ? WINCE_TRUNCATE_EXISTING
                                    : WINCE_OPEN_EXISTING;

  HANDLE h = CreateFileW(wide, access,
                         WINCE_FILE_SHARE_READ | WINCE_FILE_SHARE_WRITE,
                         NULL, disposition, WINCE_FILE_ATTRIBUTE_NORMAL,
                         NULL);
  free(wide);
  if (h == WINCE_INVALID_HANDLE_VALUE)
    __wince_set_errno_from_last_error();
  return h;
}

static int alloc_fd(void) {
  for (int i = 3; i < MAX_FDS; ++i)
    if (fd_table[i].kind == FD_FREE)
      return i;
  errno = EMFILE;
  return -1;
}

int open(const char *path, int flags, ...) {
  HANDLE h = open_handle(path, flags);
  if (h == WINCE_INVALID_HANDLE_VALUE)
    return -1;
  int fd = alloc_fd();
  if (fd < 0) {
    CloseHandle(h);
    return -1;
  }
  fd_table[fd].kind = FD_FILE;
  fd_table[fd].handle = h;
  fd_table[fd].append = (flags & O_APPEND) != 0;
  fd_table[fd].readable = (flags & O_ACCMODE) != O_WRONLY;
  fd_table[fd].writable = (flags & O_ACCMODE) != O_RDONLY;
  if (fd_table[fd].append)
    SetFilePointer(h, 0, NULL, WINCE_FILE_END);
  return fd;
}

int creat(const char *path, int mode) {
  (void)mode;
  return open(path, O_WRONLY | O_CREAT | O_TRUNC);
}

int __wince_stdio_set_file(int fd, const char *path_utf8, int mode) {
  if (fd < 0 || fd > 2) {
    errno = EBADF;
    return -1;
  }
  int flags = (mode == 0)   ? O_RDONLY
              : (mode == 2) ? (O_WRONLY | O_CREAT | O_APPEND)
                            : (O_WRONLY | O_CREAT | O_TRUNC);
  HANDLE h = open_handle(path_utf8, flags);
  if (h == WINCE_INVALID_HANDLE_VALUE)
    return -1;
  if (fd_table[fd].kind == FD_FILE && fd_table[fd].handle != NULL)
    CloseHandle(fd_table[fd].handle);
  fd_table[fd].kind = FD_FILE;
  fd_table[fd].handle = h;
  fd_table[fd].append = (mode == 2);
  fd_table[fd].readable = (mode == 0);
  fd_table[fd].writable = (mode != 0);
  return 0;
}

ssize_t read(int fd, void *buf, size_t count) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FD_FREE ||
      !fd_table[fd].readable) {
    errno = EBADF;
    return -1;
  }
  if (fd_table[fd].kind == FD_NULL_IN)
    return 0; /* EOF */
  if (fd_table[fd].kind != FD_FILE) {
    errno = EBADF;
    return -1;
  }
  size_t done = 0;
  while (done < count) {
    DWORD chunk = (DWORD)((count - done) > 0x40000000u ? 0x40000000u
                                                        : (count - done));
    DWORD got = 0;
    if (!ReadFile(fd_table[fd].handle, (char *)buf + done, chunk, &got,
                  NULL)) {
      if (done > 0)
        break;
      return __wince_set_errno_from_last_error();
    }
    if (got == 0)
      break; /* EOF */
    done += got;
  }
  return (ssize_t)done;
}

ssize_t write(int fd, const void *buf, size_t count) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FD_FREE ||
      !fd_table[fd].writable) {
    errno = EBADF;
    return -1;
  }
  if (fd_table[fd].kind == FD_DEBUG_OUT) {
    /* Convert in chunks; OutputDebugStringW is NUL-terminated only. */
    const char *p = (const char *)buf;
    size_t remaining = count;
    while (remaining > 0) {
      char chunk[256];
      size_t n = remaining < sizeof(chunk) - 1 ? remaining
                                               : sizeof(chunk) - 1;
      memcpy(chunk, p, n);
      chunk[n] = '\0';
      uint16_t wide[256];
      __wince_utf8_to_utf16(wide, 256, chunk);
      OutputDebugStringW(wide);
      p += n;
      remaining -= n;
    }
    return (ssize_t)count;
  }
  if (fd_table[fd].kind != FD_FILE) {
    errno = EBADF;
    return -1;
  }
  if (fd_table[fd].append)
    SetFilePointer(fd_table[fd].handle, 0, NULL, WINCE_FILE_END);
  size_t done = 0;
  while (done < count) {
    DWORD chunk = (DWORD)((count - done) > 0x40000000u ? 0x40000000u
                                                        : (count - done));
    DWORD put = 0;
    if (!WriteFile(fd_table[fd].handle, (const char *)buf + done, chunk,
                   &put, NULL)) {
      if (done > 0)
        break;
      return __wince_set_errno_from_last_error();
    }
    if (put == 0) {
      errno = ENOSPC;
      return done > 0 ? (ssize_t)done : -1;
    }
    done += put;
  }
  return (ssize_t)done;
}

int close(int fd) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FD_FREE) {
    errno = EBADF;
    return -1;
  }
  int rc = 0;
  if (fd_table[fd].kind == FD_FILE && fd_table[fd].handle != NULL) {
    if (!CloseHandle(fd_table[fd].handle))
      rc = __wince_set_errno_from_last_error();
  }
  fd_table[fd].kind = FD_FREE;
  fd_table[fd].handle = NULL;
  return rc;
}

off_t lseek(int fd, off_t offset, int whence) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind != FD_FILE) {
    errno = (fd >= 0 && fd < MAX_FDS && fd_table[fd].kind != FD_FREE)
                ? ESPIPE
                : EBADF;
    return -1;
  }
  DWORD method = whence == SEEK_SET   ? WINCE_FILE_BEGIN
                 : whence == SEEK_CUR ? WINCE_FILE_CURRENT
                 : whence == SEEK_END ? WINCE_FILE_END
                                      : 0xFFFFFFFFu;
  if (method == 0xFFFFFFFFu) {
    errno = EINVAL;
    return -1;
  }
  /* 32-bit offsets only in Phase 1b (files >2GiB need the high word). */
  DWORD pos = SetFilePointer(fd_table[fd].handle, (int32_t)offset, NULL,
                             method);
  if (pos == WINCE_INVALID_SET_FILE_POINTER && GetLastError() != 0)
    return __wince_set_errno_from_last_error();
  return (off_t)pos;
}

int unlink(const char *path) {
  uint16_t *wide = __wince_path_to_utf16(path);
  if (wide == NULL)
    return -1;
  BOOL ok = DeleteFileW(wide);
  free(wide);
  return ok ? 0 : __wince_set_errno_from_last_error();
}

int access(const char *path, int mode) {
  (void)mode; /* existence only; permission bits are not modelled */
  uint16_t *wide = __wince_path_to_utf16(path);
  if (wide == NULL)
    return -1;
  DWORD attrs = GetFileAttributesW(wide);
  free(wide);
  if (attrs == WINCE_INVALID_FILE_ATTRIBUTES)
    return __wince_set_errno_from_last_error();
  return 0;
}

char *getcwd(char *buf, size_t size) {
  const char *cwd = cwd_utf8 != NULL ? cwd_utf8 : "\\";
  size_t len = strlen(cwd);
  if (buf == NULL) {
    buf = (char *)malloc(len + 1);
    if (buf == NULL) {
      errno = ENOMEM;
      return NULL;
    }
  } else if (size < len + 1) {
    errno = ERANGE;
    return NULL;
  }
  memcpy(buf, cwd, len + 1);
  return buf;
}

int chdir(const char *path) {
  uint16_t *wide = __wince_path_to_utf16(path);
  if (wide == NULL)
    return -1;
  DWORD attrs = GetFileAttributesW(wide);
  free(wide);
  if (attrs == WINCE_INVALID_FILE_ATTRIBUTES)
    return __wince_set_errno_from_last_error();
  if ((attrs & WINCE_FILE_ATTRIBUTE_DIRECTORY) == 0) {
    errno = ENOTDIR;
    return -1;
  }
  /* Store the resolved absolute form (before UTF-16 conversion the
   * join already happened; recompute it in UTF-8). */
  char joined[MAX_PATH_UTF8];
  if (path[0] == '/' || path[0] == '\\') {
    if (strlen(path) + 1 > sizeof(joined)) {
      errno = ENAMETOOLONG;
      return -1;
    }
    strcpy(joined, path);
  } else {
    const char *base = cwd_utf8 != NULL ? cwd_utf8 : "\\";
    if (strlen(base) + 1 + strlen(path) + 1 > sizeof(joined)) {
      errno = ENAMETOOLONG;
      return -1;
    }
    strcpy(joined, base);
    size_t len = strlen(joined);
    if (len == 0 || joined[len - 1] != '\\')
      strcat(joined, "\\");
    strcat(joined, path);
  }
  for (size_t i = 0; joined[i] != '\0'; ++i)
    if (joined[i] == '/')
      joined[i] = '\\';
  size_t len = strlen(joined);
  while (len > 1 && joined[len - 1] == '\\')
    joined[--len] = '\0';
  char *fresh = strdup(joined);
  if (fresh == NULL) {
    errno = ENOMEM;
    return -1;
  }
  free(cwd_utf8);
  cwd_utf8 = fresh;
  return 0;
}

int isatty(int fd) {
  (void)fd;
  return 0;
}
