//===-- WinCE fd table ------------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Ported from libc-min/src/file.c (stage L1 subset; see fd.h).
//
//===----------------------------------------------------------------------===//

#include "src/__support/OSUtil/wince/fd.h"

#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/errno.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/macros/config.h"
#include "src/string/memory_utils/inline_memcpy.h"

#include <stddef.h>
#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace {

struct FdEntry {
  FdKind kind = FdKind::FREE;
  HANDLE handle = nullptr;
  char *path = nullptr; // resolved absolute '/'-path for FILE
  bool append = false;
  bool readable = false;
  bool writable = false;
};

FdEntry fd_table[MAX_FDS];
char *cwd_utf8 = nullptr; // normalised '/'-path, no trailing '/'
                          // except root "/"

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
  if (out == nullptr)
    return nullptr;
  inline_memcpy(out, s, n + 1);
  return out;
}

void clear_entry(FdEntry &e) {
  e.kind = FdKind::FREE;
  e.handle = nullptr;
  e.path = nullptr;
  e.append = false;
  e.readable = false;
  e.writable = false;
}

int release_slot(int fd) {
  FdEntry &e = fd_table[fd];
  int rc = 0;
  if (e.kind == FdKind::FILE && e.handle != nullptr) {
    if (!::CloseHandle(e.handle))
      rc = last_errno();
  }
  heap_free(e.path);
  clear_entry(e);
  return rc;
}

// Fold "." / ".." / duplicate separators in an absolute path.
// Input separators may be '/' or '\\'; output uses '/'.
char *normalise_absolute(const char *joined, int *error) {
  size_t len = str_len(joined);
  if (len + 1 > MAX_PATH_UTF8) {
    *error = ENAMETOOLONG;
    return nullptr;
  }
  char work[MAX_PATH_UTF8];
  inline_memcpy(work, joined, len + 1);
  for (size_t i = 0; i < len; ++i)
    if (work[i] == '\\')
      work[i] = '/';

  const char *comp[256];
  size_t ncomp = 0;
  char *p = work;
  while (*p != '\0') {
    while (*p == '/')
      ++p;
    if (*p == '\0')
      break;
    char *start = p;
    while (*p != '\0' && *p != '/')
      ++p;
    if (*p == '/')
      *p++ = '\0';
    if (str_eq(start, "."))
      continue;
    if (str_eq(start, "..")) {
      if (ncomp > 0)
        --ncomp;
      continue;
    }
    if (ncomp >= sizeof(comp) / sizeof(comp[0])) {
      *error = ENAMETOOLONG;
      return nullptr;
    }
    comp[ncomp++] = start;
  }

  size_t out_len = 1; // leading '/'
  for (size_t i = 0; i < ncomp; ++i)
    out_len += str_len(comp[i]) + 1;
  auto *out = static_cast<char *>(heap_alloc(out_len + 1));
  if (out == nullptr) {
    *error = ENOMEM;
    return nullptr;
  }
  size_t pos = 0;
  if (ncomp == 0)
    out[pos++] = '/';
  for (size_t i = 0; i < ncomp; ++i) {
    out[pos++] = '/';
    size_t n = str_len(comp[i]);
    inline_memcpy(out + pos, comp[i], n);
    pos += n;
  }
  out[pos] = '\0';
  return out;
}

int alloc_fd() {
  for (int i = 0; i < MAX_FDS; ++i)
    if (fd_table[i].kind == FdKind::FREE)
      return i;
  return -1;
}

} // namespace

const char *cwd() { return cwd_utf8 != nullptr ? cwd_utf8 : "/"; }

char *resolve_path(const char *path, int *error) {
  if (path == nullptr || path[0] == '\0') {
    *error = ENOENT;
    return nullptr;
  }
  if (path[0] == '/' || path[0] == '\\')
    return normalise_absolute(path, error);
  const char *base = cwd();
  size_t base_len = str_len(base);
  size_t path_len = str_len(path);
  if (base_len + 1 + path_len + 1 > MAX_PATH_UTF8) {
    *error = ENAMETOOLONG;
    return nullptr;
  }
  char joined[MAX_PATH_UTF8];
  inline_memcpy(joined, base, base_len);
  size_t pos = base_len;
  if (pos == 0 || joined[pos - 1] != '/')
    joined[pos++] = '/';
  inline_memcpy(joined + pos, path, path_len + 1);
  return normalise_absolute(joined, error);
}

WCHAR *resolved_to_utf16(const char *resolved, int *error) {
  // '/' -> '\\' at the OS boundary.
  size_t len = str_len(resolved);
  if (len + 1 > MAX_PATH_UTF8) {
    *error = ENAMETOOLONG;
    return nullptr;
  }
  char backslash[MAX_PATH_UTF8];
  inline_memcpy(backslash, resolved, len + 1);
  for (size_t i = 0; i < len; ++i)
    if (backslash[i] == '/')
      backslash[i] = '\\';
  size_t units = __wince_utf8_to_utf16_len(backslash);
  auto *out =
      static_cast<WCHAR *>(heap_alloc((units + 1) * sizeof(WCHAR)));
  if (out == nullptr) {
    *error = ENOMEM;
    return nullptr;
  }
  __wince_utf8_to_utf16(out, units + 1, backslash);
  return out;
}

int set_cwd(const char *path) {
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return error;
  heap_free(cwd_utf8);
  cwd_utf8 = resolved;
  return 0;
}

void fd_init(const char *module_path_utf8) {
  for (int i = 0; i < MAX_FDS; ++i)
    clear_entry(fd_table[i]);
  fd_table[0].kind = FdKind::NULL_IN;
  fd_table[0].readable = true;
  fd_table[1].kind = FdKind::DEBUG_OUT;
  fd_table[1].writable = true;
  fd_table[2].kind = FdKind::DEBUG_OUT;
  fd_table[2].writable = true;

  heap_free(cwd_utf8);
  cwd_utf8 = nullptr;
  if (module_path_utf8 != nullptr && module_path_utf8[0] != '\0') {
    const char *slash = nullptr;
    for (const char *p = module_path_utf8; *p != '\0'; ++p)
      if (*p == '\\' || *p == '/')
        slash = p;
    if (slash != nullptr && slash != module_path_utf8) {
      size_t len = static_cast<size_t>(slash - module_path_utf8);
      auto *dir = static_cast<char *>(heap_alloc(len + 1));
      if (dir != nullptr) {
        inline_memcpy(dir, module_path_utf8, len);
        dir[len] = '\0';
        int error = 0;
        cwd_utf8 = normalise_absolute(dir, &error);
        heap_free(dir);
      }
    }
  }
  if (cwd_utf8 == nullptr)
    cwd_utf8 = str_dup("/");
}

void fd_fini() {
  for (int i = 0; i < MAX_FDS; ++i)
    if (fd_table[i].kind != FdKind::FREE)
      release_slot(i);
}

ErrorOr<int> fd_open(const char *path, OpenAccess access,
                     OpenDisposition disposition, bool append) {
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return Error(error);
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr) {
    heap_free(resolved);
    return Error(error);
  }

  DWORD win_access = 0;
  if (access == OpenAccess::READ || access == OpenAccess::RDWR)
    win_access |= GENERIC_READ;
  if (access == OpenAccess::WRITE || access == OpenAccess::RDWR)
    win_access |= GENERIC_WRITE;
  DWORD win_disposition = OPEN_EXISTING;
  switch (disposition) {
  case OpenDisposition::EXISTING:
    win_disposition = OPEN_EXISTING;
    break;
  case OpenDisposition::CREATE_TRUNCATE:
    win_disposition = CREATE_ALWAYS;
    break;
  case OpenDisposition::CREATE_APPEND:
    win_disposition = OPEN_ALWAYS;
    break;
  case OpenDisposition::CREATE_EXCLUSIVE:
    win_disposition = CREATE_NEW;
    break;
  }

  HANDLE handle = ::CreateFileW(wide, win_access, FILE_SHARE_RW, nullptr,
                                win_disposition, FILE_ATTRIBUTE_NORMAL,
                                nullptr);
  heap_free(wide);
  if (handle == INVALID_HANDLE_VALUE) {
    int e = last_errno();
    heap_free(resolved);
    return Error(e);
  }

  int fd = alloc_fd();
  if (fd < 0) {
    ::CloseHandle(handle);
    heap_free(resolved);
    return Error(EMFILE);
  }
  FdEntry &e = fd_table[fd];
  e.kind = FdKind::FILE;
  e.handle = handle;
  e.path = resolved;
  e.append = append;
  e.readable = access == OpenAccess::READ || access == OpenAccess::RDWR;
  e.writable = access == OpenAccess::WRITE || access == OpenAccess::RDWR;
  if (append) {
    // Position at EOF now; fd_write re-seeks before each write so
    // appends stay at the end even after reads (POSIX O_APPEND).
    ::SetFilePointer(handle, 0, nullptr, FILE_END);
  }
  return fd;
}

IoResult fd_read(int fd, void *buf, size_t count) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FdKind::FREE)
    return {0, EBADF};
  FdEntry &e = fd_table[fd];
  if (e.kind == FdKind::NULL_IN)
    return {0, 0}; // EOF
  if (e.kind != FdKind::FILE || !e.readable)
    return {0, EBADF};
  DWORD nread = 0;
  DWORD want = count > 0x7fffffffu ? 0x7fffffffu
                                   : static_cast<DWORD>(count);
  if (!::ReadFile(e.handle, buf, want, &nread, nullptr))
    return {0, last_errno()};
  return {nread, 0};
}

IoResult fd_write(int fd, const void *buf, size_t count) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FdKind::FREE)
    return {0, EBADF};
  FdEntry &e = fd_table[fd];
  if (e.kind == FdKind::DEBUG_OUT) {
    // OutputDebugStringW takes a NUL-terminated UTF-16 string;
    // convert in chunks.  The byte count reported is the input
    // count (stdio only needs success/length agreement).
    const char *p = static_cast<const char *>(buf);
    size_t remaining = count;
    while (remaining > 0) {
      char chunk[256];
      size_t n = remaining < sizeof(chunk) - 1 ? remaining
                                               : sizeof(chunk) - 1;
      inline_memcpy(chunk, p, n);
      chunk[n] = '\0';
      size_t units = __wince_utf8_to_utf16_len(chunk);
      auto *wide =
          static_cast<WCHAR *>(heap_alloc((units + 1) * sizeof(WCHAR)));
      if (wide == nullptr)
        return {0, ENOMEM};
      __wince_utf8_to_utf16(wide, units + 1, chunk);
      ::OutputDebugStringW(wide);
      heap_free(wide);
      p += n;
      remaining -= n;
    }
    return {count, 0};
  }
  if (e.kind != FdKind::FILE || !e.writable)
    return {0, EBADF};
  if (e.append)
    ::SetFilePointer(e.handle, 0, nullptr, FILE_END);
  DWORD nwritten = 0;
  DWORD want = count > 0x7fffffffu ? 0x7fffffffu
                                   : static_cast<DWORD>(count);
  if (!::WriteFile(e.handle, buf, want, &nwritten, nullptr))
    return {0, last_errno()};
  return {nwritten, 0};
}

ErrorOr<int64_t> fd_seek(int fd, int64_t offset, int whence) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind != FdKind::FILE)
    return Error(ESPIPE);
  DWORD method = FILE_BEGIN;
  if (whence == 1)
    method = FILE_CURRENT;
  else if (whence == 2)
    method = FILE_END;
  else if (whence != 0)
    return Error(EINVAL);
  int32_t low = static_cast<int32_t>(offset & 0xffffffff);
  int32_t high = static_cast<int32_t>(offset >> 32);
  DWORD result = ::SetFilePointer(fd_table[fd].handle, low, &high, method);
  if (result == INVALID_SET_FILE_POINTER) {
    int e = last_errno();
    if (e != 0)
      return Error(e);
  }
  return (static_cast<int64_t>(high) << 32) | result;
}

int fd_close(int fd) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FdKind::FREE)
    return EBADF;
  return release_slot(fd);
}

bool fd_is_open(int fd) {
  return fd >= 0 && fd < MAX_FDS && fd_table[fd].kind != FdKind::FREE;
}
bool fd_readable(int fd) {
  return fd_is_open(fd) && fd_table[fd].readable;
}
bool fd_writable(int fd) {
  return fd_is_open(fd) && fd_table[fd].writable;
}

namespace {

// Resolve + convert a path for a direct OS call.  Caller frees
// both buffers with heap_free.  Returns 0 or an errno value.
int path_to_wide(const char *path, char **resolved_out, WCHAR **wide_out) {
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return error;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr) {
    heap_free(resolved);
    return error;
  }
  *resolved_out = resolved;
  *wide_out = wide;
  return 0;
}

} // namespace

int remove_path(const char *path) {
  char *resolved = nullptr;
  WCHAR *wide = nullptr;
  int error = path_to_wide(path, &resolved, &wide);
  if (error != 0)
    return error;
  int rc = 0;
  DWORD attrs = ::GetFileAttributesW(wide);
  if (attrs == INVALID_FILE_ATTRIBUTES) {
    rc = last_errno();
  } else if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
    if (!::RemoveDirectoryW(wide))
      rc = last_errno();
  } else if (!::DeleteFileW(wide)) {
    rc = last_errno();
  }
  heap_free(wide);
  heap_free(resolved);
  return rc;
}

int rename_path(const char *old_path, const char *new_path) {
  char *old_resolved = nullptr;
  WCHAR *old_wide = nullptr;
  int error = path_to_wide(old_path, &old_resolved, &old_wide);
  if (error != 0)
    return error;
  char *new_resolved = nullptr;
  WCHAR *new_wide = nullptr;
  error = path_to_wide(new_path, &new_resolved, &new_wide);
  if (error != 0) {
    heap_free(old_wide);
    heap_free(old_resolved);
    return error;
  }
  int rc = 0;
  if (!::MoveFileW(old_wide, new_wide)) {
    // MoveFileW does not replace an existing destination on CE.
    // POSIX rename does (for files), so delete the destination
    // file and retry once.  Directory replacement and renaming
    // over an open file are L3 (trash emulation) territory.
    DWORD attrs = ::GetFileAttributesW(new_wide);
    if (attrs != INVALID_FILE_ATTRIBUTES &&
        (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
        ::DeleteFileW(new_wide) && ::MoveFileW(old_wide, new_wide)) {
      rc = 0;
    } else {
      rc = last_errno();
    }
  }
  heap_free(new_wide);
  heap_free(new_resolved);
  heap_free(old_wide);
  heap_free(old_resolved);
  return rc;
}

int stdio_set_file(int fd, const char *path_utf8, int mode) {
  if (fd < 0 || fd > 2)
    return EBADF;
  OpenAccess access = mode == 0 ? OpenAccess::READ : OpenAccess::WRITE;
  OpenDisposition disposition = mode == 0   ? OpenDisposition::EXISTING
                                : mode == 2 ? OpenDisposition::CREATE_APPEND
                                            : OpenDisposition::CREATE_TRUNCATE;
  // Open into a scratch slot first so a failure leaves stdio intact,
  // then move the entry onto the stdio slot.
  auto scratch = fd_open(path_utf8, access, disposition, mode == 2);
  if (!scratch.has_value())
    return scratch.error();
  release_slot(fd);
  fd_table[fd] = fd_table[scratch.value()];
  clear_entry(fd_table[scratch.value()]);
  return 0;
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
