//===-- WinCE fd table ------------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Ported from libc-min/src/file.c (stage L3 completes the table;
// see fd.h).  The unlink-to-trash emulation and its FSD-busy
// backoff carry measured device behaviour (QEMU posix-run9/10 in
// the libc-min record): MoveFileW moves in-use files on CE, a
// failed first MoveFileW poisons a rename-replace retry, and
// DeleteFileW can report a sharing violation for a just-renamed
// file whose handles are all closed.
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

// Weak hooks into the socket layer (stage L5), as in libc-min:
// programs that never open a socket do not pull it (or a ws2
// import) into the link.  A SOCKET fd can only exist when that
// layer is linked, so the hooks are non-null whenever one does.
extern "C" {
__attribute__((weak)) int64_t __wince_socket_read(uintptr_t sock, void *buf,
                                                  size_t count, int *error);
__attribute__((weak)) int64_t __wince_socket_write(uintptr_t sock,
                                                   const void *buf,
                                                   size_t count, int *error);
__attribute__((weak)) int __wince_socket_close(uintptr_t sock);
__attribute__((weak)) int __wince_socket_set_nonblock(uintptr_t sock,
                                                      int nonblock);
}

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace {

struct FdEntry {
  FdKind kind = FdKind::FREE;
  HANDLE handle = nullptr;
  uintptr_t sock = ~uintptr_t(0); // SOCKET only
  char *path = nullptr; // resolved absolute '/'-path for FILE/DIR
  int *refcount = nullptr; // shared by dup'd slots; null = unshared
  int flags = 0;
  bool append = false;
  bool nonblock = false;
  bool readable = false;
  bool writable = false;
  bool shutdown_rd = false; // SOCKET only
  bool shutdown_wr = false; // SOCKET only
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

// The volume is case-insensitive; compare ASCII-folded.
bool path_equal_ci(const char *a, const char *b) {
  for (;; ++a, ++b) {
    unsigned char ca = static_cast<unsigned char>(*a);
    unsigned char cb = static_cast<unsigned char>(*b);
    if (ca >= 'A' && ca <= 'Z')
      ca = static_cast<unsigned char>(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z')
      cb = static_cast<unsigned char>(cb - 'A' + 'a');
    if (ca != cb)
      return false;
    if (ca == '\0')
      return true;
  }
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
  e.sock = ~uintptr_t(0);
  e.path = nullptr;
  e.refcount = nullptr;
  e.flags = 0;
  e.append = false;
  e.nonblock = false;
  e.readable = false;
  e.writable = false;
  e.shutdown_rd = false;
  e.shutdown_wr = false;
}

// Advisory locks, process-local.  Record locks are keyed by
// resolved path with POSIX self-semantics (a process never
// conflicts with itself; closing any fd for the file drops them).
// flock locks are keyed by open-file-description identity (the
// shared refcount block, allocated on first flock so dup shares).
// Cross-process exclusion is NOT provided: the device LockFileEx
// entry point exists but its semantics are unmeasured.
constexpr int MAX_LOCKS = 64;
struct RecLock {
  char *path = nullptr;
  int type = 0;
  int64_t start = 0;
  int64_t len = 0; // 0 = to EOF
};
RecLock rec_locks[MAX_LOCKS];
struct FlockEntry {
  void *desc = nullptr; // refcount block of the owning description
  char *path = nullptr;
  int type = 0; // LOCK_SH / LOCK_EX
};
FlockEntry flock_table[MAX_LOCKS];

void drop_rec_locks(const char *path) {
  if (path == nullptr)
    return;
  for (int i = 0; i < MAX_LOCKS; ++i)
    if (rec_locks[i].path != nullptr && str_eq(rec_locks[i].path, path)) {
      heap_free(rec_locks[i].path);
      rec_locks[i].path = nullptr;
    }
}

void drop_flocks(void *desc) {
  if (desc == nullptr)
    return;
  for (int i = 0; i < MAX_LOCKS; ++i)
    if (flock_table[i].desc == desc) {
      heap_free(flock_table[i].path);
      flock_table[i].path = nullptr;
      flock_table[i].desc = nullptr;
    }
}

void pending_delete_handle_closed(HANDLE handle);
void sweep_pending_deletes(bool with_retry);

int release_slot(int fd) {
  FdEntry &e = fd_table[fd];
  drop_rec_locks(e.path);
  if (e.refcount != nullptr && --(*e.refcount) > 0) {
    clear_entry(e);
    return 0;
  }
  int rc = 0;
  if (e.kind == FdKind::FILE && e.handle != nullptr) {
    HANDLE handle = e.handle;
    if (!::CloseHandle(handle))
      rc = last_errno();
    pending_delete_handle_closed(handle);
  } else if (e.kind == FdKind::SOCKET && __wince_socket_close != nullptr) {
    rc = __wince_socket_close(e.sock);
  }
  drop_flocks(e.refcount);
  heap_free(e.path);
  heap_free(e.refcount);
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

char *join_resolve(const char *base, const char *path, int *error) {
  size_t base_len = str_len(base);
  size_t path_len = str_len(path);
  if (base_len + 1 + path_len + 1 > MAX_PATH_UTF8) {
    *error = ENAMETOOLONG;
    return nullptr;
  }
  char joined[MAX_PATH_UTF8];
  inline_memcpy(joined, base, base_len);
  joined[base_len] = '/';
  inline_memcpy(joined + base_len + 1, path, path_len + 1);
  return normalise_absolute(joined, error);
}

bool is_sharing_error(DWORD err) {
  return err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION;
}

// DeleteFileW retrying a sharing/lock violation with backoff
// (total ~1.3s).  Returns true on success.
bool delete_wide_retry(const WCHAR *wide, DWORD *err_out) {
  static const DWORD backoff_ms[] = {5, 10, 20, 40, 80, 160, 320, 640};
  for (size_t i = 0;; ++i) {
    if (::DeleteFileW(wide))
      return true;
    DWORD err = ::GetLastError();
    if (!is_sharing_error(err) ||
        i >= sizeof(backoff_ms) / sizeof(backoff_ms[0])) {
      *err_out = err;
      return false;
    }
    ::Sleep(backoff_ms[i]);
  }
}

bool delete_resolved_retry(const char *resolved, bool with_retry) {
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return false;
  DWORD err = 0;
  bool ok;
  if (with_retry) {
    ok = delete_wide_retry(wide, &err);
  } else {
    ok = ::DeleteFileW(wide) != 0;
    err = ::GetLastError();
  }
  heap_free(wide);
  // Already gone is as good as deleted for trash bookkeeping.
  return ok || err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
}

struct PendingDelete {
  char *trash_path; // resolved '/'-path inside the trash dir
  HANDLE *handles;  // distinct handles open at unlink time
  size_t handle_count;
  PendingDelete *next;
};
PendingDelete *pending_deletes = nullptr;
unsigned trash_counter = 0;

void sweep_pending_deletes(bool with_retry) {
  PendingDelete **link = &pending_deletes;
  while (*link != nullptr) {
    PendingDelete *entry = *link;
    if (entry->handle_count == 0 &&
        delete_resolved_retry(entry->trash_path, with_retry)) {
      *link = entry->next;
      heap_free(entry->trash_path);
      heap_free(entry->handles);
      heap_free(entry);
    } else {
      link = &entry->next;
    }
  }
}

void pending_delete_handle_closed(HANDLE handle) {
  for (PendingDelete *entry = pending_deletes; entry != nullptr;
       entry = entry->next) {
    for (size_t i = 0; i < entry->handle_count; ++i) {
      if (entry->handles[i] == handle) {
        entry->handles[i] = entry->handles[--entry->handle_count];
        break;
      }
    }
  }
  sweep_pending_deletes(false);
}

// Trash directory at the root of the file's volume: the first path
// component is the volume on CE ("/Storage Card/..."), so the
// rename stays on one volume and the file leaves its directory at
// once.  Created on demand and left behind (empty) for reuse.
char *make_trash_path(const char *resolved) {
  const char *base = resolved;
  for (const char *p = resolved; *p != '\0'; ++p)
    if (*p == '/')
      base = p + 1;
  if (base[0] == '\0')
    return nullptr;

  char dir[MAX_PATH_UTF8];
  const char *second = nullptr;
  for (const char *p = resolved + 1; *p != '\0'; ++p)
    if (*p == '/') {
      second = p;
      break;
    }
  size_t dir_len;
  if (second == nullptr) {
    const char root_trash[] = "/.wince-trash";
    dir_len = sizeof(root_trash) - 1;
    inline_memcpy(dir, root_trash, dir_len + 1);
  } else {
    size_t volume_len = static_cast<size_t>(second - resolved);
    const char suffix[] = "/.wince-trash";
    if (volume_len + sizeof(suffix) > sizeof(dir))
      return nullptr;
    inline_memcpy(dir, resolved, volume_len);
    inline_memcpy(dir + volume_len, suffix, sizeof(suffix));
    dir_len = volume_len + sizeof(suffix) - 1;
  }
  int error = 0;
  WCHAR *wide_dir = resolved_to_utf16(dir, &error);
  if (wide_dir == nullptr)
    return nullptr;
  ::CreateDirectoryW(wide_dir, nullptr); // exists is fine
  heap_free(wide_dir);

  for (int attempt = 0; attempt < 64; ++attempt) {
    // "<dir>/<base>.<tick>.<counter>" without snprintf (OS layer
    // must not depend on printf entrypoints).
    char candidate[MAX_PATH_UTF8];
    size_t pos = 0;
    auto append = [&](const char *s) {
      size_t n = str_len(s);
      if (pos + n + 1 > sizeof(candidate))
        return false;
      inline_memcpy(candidate + pos, s, n);
      pos += n;
      candidate[pos] = '\0';
      return true;
    };
    auto append_uint = [&](unsigned long v) {
      char digits[16];
      size_t n = 0;
      if (v == 0)
        digits[n++] = '0';
      while (v != 0) {
        digits[n++] = static_cast<char>('0' + v % 10);
        v /= 10;
      }
      for (size_t i = 0; i < n / 2; ++i) {
        char t = digits[i];
        digits[i] = digits[n - 1 - i];
        digits[n - 1 - i] = t;
      }
      digits[n] = '\0';
      return append(digits);
    };
    (void)dir_len;
    if (!append(dir) || !append("/") || !append(base) || !append(".") ||
        !append_uint(::GetTickCount()) || !append(".") ||
        !append_uint(trash_counter++))
      return nullptr;
    WCHAR *wide = resolved_to_utf16(candidate, &error);
    if (wide == nullptr)
      return nullptr;
    DWORD attrs = ::GetFileAttributesW(wide);
    heap_free(wide);
    if (attrs == INVALID_FILE_ATTRIBUTES)
      return str_dup(candidate);
  }
  return nullptr;
}

bool move_to_trash(const char *resolved, char **trash_out, DWORD *err_out) {
  char *trash = make_trash_path(resolved);
  if (trash == nullptr) {
    *err_out = ERROR_NOT_ENOUGH_MEMORY;
    return false;
  }
  int error = 0;
  WCHAR *wide_old = resolved_to_utf16(resolved, &error);
  WCHAR *wide_new =
      wide_old != nullptr ? resolved_to_utf16(trash, &error) : nullptr;
  if (wide_old == nullptr || wide_new == nullptr) {
    heap_free(wide_old);
    heap_free(wide_new);
    heap_free(trash);
    *err_out = ERROR_NOT_ENOUGH_MEMORY;
    return false;
  }
  static const DWORD backoff_ms[] = {5, 10, 20, 40, 80};
  bool ok = false;
  DWORD err = 0;
  for (size_t i = 0;; ++i) {
    if (::MoveFileW(wide_old, wide_new)) {
      ok = true;
      break;
    }
    err = ::GetLastError();
    if (!is_sharing_error(err) ||
        i >= sizeof(backoff_ms) / sizeof(backoff_ms[0]))
      break;
    ::Sleep(backoff_ms[i]);
  }
  heap_free(wide_old);
  heap_free(wide_new);
  if (!ok) {
    heap_free(trash);
    *err_out = err;
    return false;
  }
  *trash_out = trash;
  return true;
}

size_t collect_open_handles(const char *resolved, HANDLE *out, size_t cap) {
  size_t count = 0;
  for (int i = 0; i < MAX_FDS; ++i) {
    if (fd_table[i].kind != FdKind::FILE || fd_table[i].path == nullptr ||
        !path_equal_ci(fd_table[i].path, resolved))
      continue;
    size_t j = 0;
    while (j < count && out[j] != fd_table[i].handle)
      ++j;
    if (j == count && count < cap)
      out[count++] = fd_table[i].handle;
  }
  return count;
}

bool register_pending_delete(char *trash_path, const HANDLE *handles,
                             size_t handle_count) {
  auto *entry = static_cast<PendingDelete *>(heap_alloc(sizeof(PendingDelete)));
  if (entry == nullptr)
    return false;
  entry->handles = nullptr;
  if (handle_count > 0) {
    entry->handles =
        static_cast<HANDLE *>(heap_alloc(handle_count * sizeof(HANDLE)));
    if (entry->handles == nullptr) {
      heap_free(entry);
      return false;
    }
    inline_memcpy(entry->handles, handles, handle_count * sizeof(HANDLE));
  }
  entry->trash_path = trash_path;
  entry->handle_count = handle_count;
  entry->next = pending_deletes;
  pending_deletes = entry;
  return true;
}

// Point open fd slots at the new name after a rename (exact match
// or under a renamed directory), so path-backed operations follow
// the file.  dup'd slots share one path allocation; retarget each
// allocation once.
void retarget_fd_paths(const char *old_resolved, const char *new_resolved) {
  size_t old_len = str_len(old_resolved);
  auto **seen_old =
      static_cast<char **>(heap_alloc(MAX_FDS * sizeof(char *)));
  auto **seen_new =
      static_cast<char **>(heap_alloc(MAX_FDS * sizeof(char *)));
  if (seen_old == nullptr || seen_new == nullptr) {
    heap_free(seen_old);
    heap_free(seen_new);
    return;
  }
  size_t seen_count = 0;
  for (int i = 0; i < MAX_FDS; ++i) {
    char *path = fd_table[i].path;
    if (path == nullptr ||
        (fd_table[i].kind != FdKind::FILE && fd_table[i].kind != FdKind::DIR))
      continue;
    size_t j = 0;
    while (j < seen_count && seen_old[j] != path)
      ++j;
    if (j < seen_count) {
      fd_table[i].path = seen_new[j];
      continue;
    }
    bool under = false;
    for (size_t k = 0; k < old_len; ++k) {
      unsigned char ca = static_cast<unsigned char>(path[k]);
      unsigned char cb = static_cast<unsigned char>(old_resolved[k]);
      if (ca >= 'A' && ca <= 'Z')
        ca = static_cast<unsigned char>(ca - 'A' + 'a');
      if (cb >= 'A' && cb <= 'Z')
        cb = static_cast<unsigned char>(cb - 'A' + 'a');
      if (ca != cb)
        break;
      if (k + 1 == old_len)
        under = path[old_len] == '\0' || path[old_len] == '/';
    }
    if (!under)
      continue;
    size_t suffix_len = str_len(path + old_len);
    size_t new_len = str_len(new_resolved);
    auto *fresh = static_cast<char *>(heap_alloc(new_len + suffix_len + 1));
    if (fresh == nullptr)
      continue; // keep the stale path rather than fail the rename
    inline_memcpy(fresh, new_resolved, new_len);
    inline_memcpy(fresh + new_len, path + old_len, suffix_len + 1);
    seen_old[seen_count] = path;
    seen_new[seen_count] = fresh;
    ++seen_count;
    fd_table[i].path = fresh;
    heap_free(path);
  }
  heap_free(seen_old);
  heap_free(seen_new);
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
  return join_resolve(cwd(), path, error);
}

char *resolve_at(int dirfd, const char *path, int *error) {
  if (path == nullptr || path[0] == '\0') {
    *error = ENOENT;
    return nullptr;
  }
  if (dirfd == AT_FDCWD_VALUE || path[0] == '/' || path[0] == '\\')
    return resolve_path(path, error);
  if (dirfd < 0 || dirfd >= MAX_FDS || fd_table[dirfd].kind == FdKind::FREE) {
    *error = EBADF;
    return nullptr;
  }
  if (fd_table[dirfd].kind != FdKind::DIR || fd_table[dirfd].path == nullptr) {
    *error = ENOTDIR;
    return nullptr;
  }
  return join_resolve(fd_table[dirfd].path, path, error);
}

WCHAR *resolved_to_utf16(const char *resolved, int *error) {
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
  auto *out = static_cast<WCHAR *>(heap_alloc((units + 1) * sizeof(WCHAR)));
  if (out == nullptr) {
    *error = ENOMEM;
    return nullptr;
  }
  __wince_utf8_to_utf16(out, units + 1, backslash);
  return out;
}

int validate_components(const char *path) {
  if (path == nullptr || path[0] == '\0')
    return ENOENT;
  char *prefix = str_dup((path[0] == '/' || path[0] == '\\') ? "/" : cwd());
  if (prefix == nullptr)
    return ENOMEM;
  if (str_len(path) + 1 > MAX_PATH_UTF8) {
    heap_free(prefix);
    return ENAMETOOLONG;
  }
  char work[MAX_PATH_UTF8];
  inline_memcpy(work, path, str_len(path) + 1);
  for (size_t i = 0; work[i] != '\0'; ++i)
    if (work[i] == '\\')
      work[i] = '/';
  char *p = work;
  int rc = 0;
  while (rc == 0 && *p != '\0') {
    while (*p == '/')
      ++p;
    if (*p == '\0')
      break;
    char *comp = p;
    while (*p != '\0' && *p != '/')
      ++p;
    bool last = true;
    if (*p == '/') {
      *p++ = '\0';
      const char *rest = p;
      while (*rest == '/')
        ++rest;
      last = *rest == '\0';
    }
    if (str_eq(comp, "."))
      continue;
    if (str_eq(comp, "..")) {
      char *slash = nullptr;
      for (char *q = prefix; *q != '\0'; ++q)
        if (*q == '/')
          slash = q;
      if (slash != nullptr && slash != prefix)
        *slash = '\0';
      else {
        prefix[0] = '/';
        prefix[1] = '\0';
      }
      continue;
    }
    int error = 0;
    char *normal = join_resolve(prefix, comp, &error);
    if (normal == nullptr) {
      rc = error;
      break;
    }
    WCHAR *wide = resolved_to_utf16(normal, &error);
    if (wide == nullptr) {
      heap_free(normal);
      rc = error;
      break;
    }
    DWORD attrs = ::GetFileAttributesW(wide);
    heap_free(wide);
    if (attrs == INVALID_FILE_ATTRIBUTES && !str_eq(normal, "/")) {
      heap_free(normal);
      rc = last_errno();
      break;
    }
    if (!last && !str_eq(normal, "/") &&
        (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
      heap_free(normal);
      rc = ENOTDIR;
      break;
    }
    heap_free(prefix);
    prefix = normal;
  }
  heap_free(prefix);
  return rc;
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

int chdir_path(const char *path) {
  int rc = validate_components(path);
  if (rc != 0)
    return rc;
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return error;
  if (!str_eq(resolved, "/")) {
    WCHAR *wide = resolved_to_utf16(resolved, &error);
    if (wide == nullptr) {
      heap_free(resolved);
      return error;
    }
    DWORD attrs = ::GetFileAttributesW(wide);
    heap_free(wide);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
      heap_free(resolved);
      return last_errno();
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
      heap_free(resolved);
      return ENOTDIR;
    }
  }
  heap_free(cwd_utf8);
  cwd_utf8 = resolved;
  return 0;
}

void fd_init(const char *module_path_utf8) {
  for (int i = 0; i < MAX_FDS; ++i)
    clear_entry(fd_table[i]);
  fd_table[0].kind = FdKind::NULL_IN;
  fd_table[0].readable = true;
  fd_table[0].flags = O_RDONLY_V;
  fd_table[1].kind = FdKind::DEBUG_OUT;
  fd_table[1].writable = true;
  fd_table[1].flags = O_WRONLY_V;
  fd_table[2].kind = FdKind::DEBUG_OUT;
  fd_table[2].writable = true;
  fd_table[2].flags = O_WRONLY_V;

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
  sweep_pending_deletes(true);
}

namespace {

// Open an already-resolved path with POSIX flags.  Takes
// ownership of `resolved` only on success.
ErrorOr<int> open_resolved(char *resolved, int flags) {
  // /dev/null and /dev/zero are synthesised: std's
  // sanitize_standard_fds and Stdio::null open /dev/null O_RDWR,
  // and there is no such device file on the volume.  Takes
  // ownership of `resolved` only on success, like the rest.
  bool is_dev_null = str_eq(resolved, "/dev/null");
  bool is_dev_zero = str_eq(resolved, "/dev/zero");
  if (is_dev_null || is_dev_zero) {
    if ((flags & O_DIRECTORY_V) != 0)
      return Error(ENOTDIR);
    int fd = alloc_fd();
    if (fd < 0)
      return Error(EMFILE);
    FdEntry &e = fd_table[fd];
    clear_entry(e);
    e.kind = FdKind::NULL_DEV;
    e.path = resolved;
    e.flags = flags | (is_dev_zero ? O_BINARY_V : 0);
    e.nonblock = (flags & O_NONBLOCK_V) != 0;
    e.readable = (flags & O_ACCMODE_V) != O_WRONLY_V;
    e.writable = (flags & O_ACCMODE_V) != O_RDONLY_V;
    return fd;
  }
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  if (wide == nullptr)
    return Error(error);
  DWORD attrs = ::GetFileAttributesW(wide);
  bool exists = attrs != INVALID_FILE_ATTRIBUTES;
  bool is_dir = exists && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
  if (str_eq(resolved, "/")) {
    exists = true;
    is_dir = true;
  }

  if (is_dir) {
    heap_free(wide);
    if ((flags & O_ACCMODE_V) != O_RDONLY_V || (flags & O_TRUNC_V) != 0)
      return Error(EISDIR);
    if ((flags & (O_CREAT_V | O_EXCL_V)) == (O_CREAT_V | O_EXCL_V))
      return Error(EEXIST);
    auto fd = open_dir_fd(resolved);
    if (fd.has_value()) {
      fd_table[fd.value()].flags = flags;
      fd_table[fd.value()].nonblock = (flags & O_NONBLOCK_V) != 0;
      heap_free(resolved);
    }
    return fd;
  }
  if ((flags & O_DIRECTORY_V) != 0) {
    heap_free(wide);
    return Error(exists ? ENOTDIR : ENOENT);
  }

  DWORD access = 0;
  switch (flags & O_ACCMODE_V) {
  case O_RDONLY_V:
    access = GENERIC_READ;
    break;
  case O_WRONLY_V:
    access = GENERIC_WRITE;
    break;
  default:
    access = GENERIC_READ | GENERIC_WRITE;
    break;
  }
  DWORD disposition;
  if ((flags & O_CREAT_V) != 0)
    disposition = (flags & O_EXCL_V) != 0   ? CREATE_NEW
                  : (flags & O_TRUNC_V) != 0 ? CREATE_ALWAYS
                                             : OPEN_ALWAYS;
  else
    disposition = (flags & O_TRUNC_V) != 0 ? TRUNCATE_EXISTING : OPEN_EXISTING;

  HANDLE handle = ::CreateFileW(wide, access, FILE_SHARE_RW, nullptr,
                                disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
  heap_free(wide);
  if (handle == INVALID_HANDLE_VALUE)
    return Error(last_errno());
  int fd = alloc_fd();
  if (fd < 0) {
    ::CloseHandle(handle);
    return Error(EMFILE);
  }
  FdEntry &e = fd_table[fd];
  clear_entry(e);
  e.kind = FdKind::FILE;
  e.handle = handle;
  e.path = resolved;
  e.flags = flags;
  e.nonblock = (flags & O_NONBLOCK_V) != 0;
  e.append = (flags & O_APPEND_V) != 0;
  e.readable = (flags & O_ACCMODE_V) != O_WRONLY_V;
  e.writable = (flags & O_ACCMODE_V) != O_RDONLY_V;
  if (e.append)
    ::SetFilePointer(handle, 0, nullptr, FILE_END);
  return fd;
}

} // namespace

ErrorOr<int> fd_open_flags(int dirfd, const char *path, int flags) {
  int error = 0;
  char *resolved = resolve_at(dirfd, path, &error);
  if (resolved == nullptr)
    return Error(error);
  auto fd = open_resolved(resolved, flags);
  if (!fd.has_value())
    heap_free(resolved);
  return fd;
}

ErrorOr<int> fd_open(const char *path, OpenAccess access,
                     OpenDisposition disposition, bool append) {
  int flags = access == OpenAccess::READ    ? O_RDONLY_V
              : access == OpenAccess::WRITE ? O_WRONLY_V
                                            : O_RDWR_V;
  switch (disposition) {
  case OpenDisposition::EXISTING:
    break;
  case OpenDisposition::CREATE_TRUNCATE:
    flags |= O_CREAT_V | O_TRUNC_V;
    break;
  case OpenDisposition::CREATE_APPEND:
    flags |= O_CREAT_V | O_APPEND_V;
    break;
  case OpenDisposition::CREATE_EXCLUSIVE:
    flags |= O_CREAT_V | O_EXCL_V;
    break;
  }
  if (append)
    flags |= O_APPEND_V;
  return fd_open_flags(AT_FDCWD_VALUE, path, flags);
}


// User-buffer validation for read/write: WinCE does not turn a bad
// buffer into an error return -- ReadFile/WriteFile on an unmapped
// address faults and wedges the process in an OS dialog.  Walk the
// range with VirtualQuery and report EFAULT like POSIX instead.
bool buffer_accessible(const void *buf, size_t count, bool writable) {
  if (count == 0)
    return true;
  uintptr_t addr = reinterpret_cast<uintptr_t>(buf);
  if (addr == 0 || addr + count < addr)
    return false;
  uintptr_t end = addr + count;
  while (addr < end) {
    MEMORY_BASIC_INFORMATION info;
    if (::VirtualQuery(reinterpret_cast<const void *>(addr), &info,
                       sizeof(info)) == 0)
      return false;
    if (info.state != MEM_COMMIT || info.protect == PAGE_NOACCESS)
      return false;
    if (writable && info.protect != PAGE_READWRITE &&
        info.protect != PAGE_EXECUTE_READWRITE && info.protect != 0x08u &&
        info.protect != 0x80u)
      return false;
    uintptr_t region_end =
        reinterpret_cast<uintptr_t>(info.base_address) + info.region_size;
    if (region_end <= addr)
      return false;
    addr = region_end;
  }
  return true;
}

IoResult fd_read(int fd, void *buf, size_t count) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FdKind::FREE ||
      !fd_table[fd].readable)
    return {0, EBADF};
  if (!buffer_accessible(buf, count, /*writable=*/true))
    return {0, EFAULT};
  FdEntry &e = fd_table[fd];
  if (e.kind == FdKind::SOCKET && e.shutdown_rd)
    return {0, 0}; // EOF after shutdown(SHUT_RD)
  if (e.kind == FdKind::NULL_IN)
    return {0, 0}; // EOF
  if (e.kind == FdKind::NULL_DEV) {
    if ((e.flags & O_BINARY_V) == 0)
      return {0, 0}; // /dev/null: EOF
    auto *bytes = static_cast<unsigned char *>(buf); // /dev/zero
    for (size_t i = 0; i < count; ++i)
      bytes[i] = 0;
    return {count, 0};
  }
  if (e.kind == FdKind::DIR)
    return {0, EISDIR};
  if (e.kind == FdKind::SOCKET) {
    if (__wince_socket_read == nullptr)
      return {0, EBADF};
    int error = 0;
    int64_t n = __wince_socket_read(e.sock, buf, count, &error);
    if (n < 0)
      return {0, error != 0 ? error : EIO};
    return {static_cast<size_t>(n), 0};
  }
  if (e.kind != FdKind::FILE)
    return {0, EBADF};
  size_t done = 0;
  while (done < count) {
    DWORD chunk = static_cast<DWORD>(
        (count - done) > 0x40000000u ? 0x40000000u : (count - done));
    DWORD got = 0;
    if (!::ReadFile(e.handle, static_cast<char *>(buf) + done, chunk, &got,
                    nullptr)) {
      if (done > 0)
        break;
      return {0, last_errno()};
    }
    if (got == 0)
      break; // EOF
    done += got;
  }
  return {done, 0};
}

IoResult fd_write(int fd, const void *buf, size_t count) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FdKind::FREE)
    return {0, EBADF};
  FdEntry &e = fd_table[fd];
  if (e.kind == FdKind::DIR)
    return {0, EISDIR};
  if (!e.writable)
    return {0, EBADF};
  if (!buffer_accessible(buf, count, /*writable=*/false))
    return {0, EFAULT};
  if (e.kind == FdKind::SOCKET && e.shutdown_wr)
    return {0, EPIPE};
  if (e.kind == FdKind::SOCKET) {
    if (__wince_socket_write == nullptr)
      return {0, EBADF};
    int error = 0;
    int64_t n = __wince_socket_write(e.sock, buf, count, &error);
    if (n < 0)
      return {0, error != 0 ? error : EIO};
    return {static_cast<size_t>(n), 0};
  }
  if (e.kind == FdKind::NULL_DEV)
    return {count, 0}; // discard
  if (e.kind == FdKind::DEBUG_OUT) {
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
  if (e.kind != FdKind::FILE)
    return {0, EBADF};
  if (e.append)
    ::SetFilePointer(e.handle, 0, nullptr, FILE_END);
  size_t done = 0;
  while (done < count) {
    DWORD chunk = static_cast<DWORD>(
        (count - done) > 0x40000000u ? 0x40000000u : (count - done));
    DWORD put = 0;
    if (!::WriteFile(e.handle, static_cast<const char *>(buf) + done, chunk,
                     &put, nullptr)) {
      if (done > 0)
        break;
      return {0, last_errno()};
    }
    if (put == 0)
      return done > 0 ? IoResult{done, 0} : IoResult{0, ENOSPC};
    done += put;
  }
  return {done, 0};
}

ErrorOr<int64_t> fd_seek(int fd, int64_t offset, int whence) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FdKind::FREE)
    return Error(EBADF);
  if (fd_table[fd].kind == FdKind::NULL_DEV)
    return int64_t(0);
  if (fd_table[fd].kind != FdKind::FILE)
    return Error(ESPIPE);
  DWORD method = FILE_BEGIN;
  if (whence == 1)
    method = FILE_CURRENT;
  else if (whence == 2)
    method = FILE_END;
  else if (whence != 0)
    return Error(EINVAL);
  // A negative resulting offset is EINVAL (POSIX); WinCE reports a
  // generic error, so check the target position first.
  {
    int64_t base = 0;
    if (whence == 1 && offset < 0) {
      int32_t hi = 0;
      DWORD lo = ::SetFilePointer(fd_table[fd].handle, 0, &hi,
                                  FILE_CURRENT);
      if (lo == INVALID_SET_FILE_POINTER && last_errno() != 0)
        return Error(last_errno());
      base = (static_cast<int64_t>(static_cast<uint32_t>(hi)) << 32) | lo;
    } else if (whence == 2 && offset < 0) {
      BY_HANDLE_FILE_INFORMATION info;
      if (!::GetFileInformationByHandle(fd_table[fd].handle, &info))
        return Error(last_errno());
      base = (static_cast<int64_t>(info.file_size_high) << 32) |
             info.file_size_low;
    }
    if (base + offset < 0)
      return Error(EINVAL);
  }
  int32_t low = static_cast<int32_t>(offset & 0xffffffff);
  int32_t high = static_cast<int32_t>(offset >> 32);
  DWORD result = ::SetFilePointer(fd_table[fd].handle, low, &high, method);
  if (result == INVALID_SET_FILE_POINTER) {
    int e = last_errno();
    if (e != 0)
      return Error(e);
  }
  return (static_cast<int64_t>(static_cast<uint32_t>(high)) << 32) | result;
}

namespace {

int positioned_fd_ok(int fd, bool for_write) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FdKind::FREE ||
      (for_write ? !fd_table[fd].writable : !fd_table[fd].readable))
    return EBADF;
  if (fd_table[fd].kind == FdKind::DIR)
    return EISDIR;
  if (fd_table[fd].kind != FdKind::FILE)
    return ESPIPE;
  return 0;
}

} // namespace

IoResult fd_pread(int fd, void *buf, size_t count, int64_t offset) {
  int rc = positioned_fd_ok(fd, false);
  if (rc != 0)
    return {0, rc};
  if (offset < 0)
    return {0, EINVAL};
  auto saved = fd_seek(fd, 0, 1);
  if (!saved.has_value())
    return {0, saved.error()};
  auto sought = fd_seek(fd, offset, 0);
  if (!sought.has_value())
    return {0, sought.error()};
  IoResult result = fd_read(fd, buf, count);
  fd_seek(fd, saved.value(), 0); // restore even on read error
  return result;
}

IoResult fd_pwrite(int fd, const void *buf, size_t count, int64_t offset) {
  int rc = positioned_fd_ok(fd, true);
  if (rc != 0)
    return {0, rc};
  if (offset < 0)
    return {0, EINVAL};
  if (fd_table[fd].append)
    return fd_write(fd, buf, count); // appends; offset ignored
  auto saved = fd_seek(fd, 0, 1);
  if (!saved.has_value())
    return {0, saved.error()};
  auto sought = fd_seek(fd, offset, 0);
  if (!sought.has_value())
    return {0, sought.error()};
  IoResult result = fd_write(fd, buf, count);
  fd_seek(fd, saved.value(), 0);
  return result;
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
FdKind fd_kind(int fd) {
  if (fd < 0 || fd >= MAX_FDS)
    return FdKind::FREE;
  return fd_table[fd].kind;
}
HANDLE fd_handle(int fd) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind != FdKind::FILE)
    return nullptr;
  return fd_table[fd].handle;
}
const char *fd_path(int fd) {
  if (fd < 0 || fd >= MAX_FDS)
    return nullptr;
  return fd_table[fd].path;
}
ErrorOr<int> fd_flags(int fd) {
  if (!fd_is_open(fd))
    return Error(EBADF);
  return fd_table[fd].flags;
}
bool fd_nonblock(int fd) {
  return fd_is_open(fd) && fd_table[fd].nonblock;
}

int fd_set_nonblock(int fd, bool nonblock) {
  if (!fd_is_open(fd))
    return EBADF;
  // File status flags are shared across dup'd slots.
  for (int i = 0; i < MAX_FDS; ++i) {
    if (fd_table[i].kind == FdKind::FREE)
      continue;
    if (i != fd && (fd_table[fd].refcount == nullptr ||
                    fd_table[i].refcount != fd_table[fd].refcount))
      continue;
    fd_table[i].nonblock = nonblock;
    if (nonblock)
      fd_table[i].flags |= O_NONBLOCK_V;
    else
      fd_table[i].flags &= ~O_NONBLOCK_V;
  }
  return 0;
}

ErrorOr<int> fd_dup(int oldfd, int minfd, int exactfd) {
  if (!fd_is_open(oldfd))
    return Error(EBADF);
  if (exactfd >= 0) {
    if (exactfd >= MAX_FDS)
      return Error(EBADF);
    if (exactfd == oldfd)
      return exactfd;
  }
  int newfd = exactfd;
  if (newfd < 0) {
    for (int i = minfd < 0 ? 0 : minfd; i < MAX_FDS; ++i)
      if (fd_table[i].kind == FdKind::FREE) {
        newfd = i;
        break;
      }
    if (newfd < 0)
      return Error(EMFILE);
  }
  if (fd_table[oldfd].refcount == nullptr) {
    auto *rc = static_cast<int *>(heap_alloc(sizeof(int)));
    if (rc == nullptr)
      return Error(ENOMEM);
    *rc = 1;
    fd_table[oldfd].refcount = rc;
  }
  if (fd_table[newfd].kind != FdKind::FREE)
    release_slot(newfd);
  fd_table[newfd] = fd_table[oldfd];
  ++(*fd_table[newfd].refcount);
  return newfd;
}

int fd_setfl(int fd, int flags) {
  if (!fd_is_open(fd))
    return EBADF;
  bool nonblock = (flags & O_NONBLOCK_V) != 0;
  if (fd_table[fd].kind == FdKind::SOCKET &&
      __wince_socket_set_nonblock != nullptr) {
    int rc = __wince_socket_set_nonblock(fd_table[fd].sock, nonblock ? 1 : 0);
    if (rc != 0)
      return rc;
  }
  // O_APPEND is a description flag: update dup'd slots too.
  for (int i = 0; i < MAX_FDS; ++i) {
    if (fd_table[i].kind == FdKind::FREE)
      continue;
    if (i != fd && (fd_table[fd].refcount == nullptr ||
                    fd_table[i].refcount != fd_table[fd].refcount))
      continue;
    fd_table[i].append = (flags & O_APPEND_V) != 0;
    if (fd_table[i].append)
      fd_table[i].flags |= O_APPEND_V;
    else
      fd_table[i].flags &= ~O_APPEND_V;
  }
  return fd_set_nonblock(fd, nonblock);
}

int fd_record_lock(int fd, int type, int64_t start, int64_t len) {
  if (!fd_is_open(fd))
    return EBADF;
  if (fd_table[fd].path == nullptr ||
      (type != 0 && type != 1 && type != 2)) // F_RDLCK/F_WRLCK/F_UNLCK
    return EINVAL;
  if (type == 2) {
    int64_t ustart = start;
    int64_t uend = len == 0 ? -1 : ustart + len;
    for (int i = 0; i < MAX_LOCKS; ++i) {
      RecLock &r = rec_locks[i];
      if (r.path == nullptr || !str_eq(r.path, fd_table[fd].path))
        continue;
      int64_t rend = r.len == 0 ? -1 : r.start + r.len;
      bool overlaps = (uend < 0 || r.start < uend) &&
                      (rend < 0 || ustart < rend);
      if (overlaps) {
        heap_free(r.path);
        r.path = nullptr;
      }
    }
    return 0;
  }
  for (int i = 0; i < MAX_LOCKS; ++i) {
    if (rec_locks[i].path != nullptr)
      continue;
    rec_locks[i].path = str_dup(fd_table[fd].path);
    if (rec_locks[i].path == nullptr)
      return ENOMEM;
    rec_locks[i].type = type;
    rec_locks[i].start = start;
    rec_locks[i].len = len;
    return 0;
  }
  return ENOLCK;
}

int fd_flock(int fd, int operation) {
  if (!fd_is_open(fd))
    return EBADF;
  int type = operation & (1 | 2 | 8); // LOCK_SH|LOCK_EX|LOCK_UN
  if (type != 1 && type != 2 && type != 8)
    return EINVAL;
  if (fd_table[fd].refcount == nullptr) {
    auto *rc = static_cast<int *>(heap_alloc(sizeof(int)));
    if (rc == nullptr)
      return ENOMEM;
    *rc = 1;
    fd_table[fd].refcount = rc;
  }
  void *desc = fd_table[fd].refcount;
  const char *path = fd_table[fd].path != nullptr ? fd_table[fd].path : "";
  if (type == 8) { // LOCK_UN
    drop_flocks(desc);
    return 0;
  }
  for (;;) {
    bool conflict = false;
    for (int i = 0; i < MAX_LOCKS; ++i) {
      FlockEntry &e = flock_table[i];
      if (e.desc == nullptr || e.desc == desc || !str_eq(e.path, path))
        continue;
      if (type == 2 || e.type == 2)
        conflict = true;
    }
    if (!conflict)
      break;
    if ((operation & 4) != 0) // LOCK_NB
      return EWOULDBLOCK;
    ::Sleep(10); // blocking flock: poll (no wait queue in fd layer)
  }
  for (int i = 0; i < MAX_LOCKS; ++i)
    if (flock_table[i].desc == desc) {
      flock_table[i].type = type; // convert existing lock
      return 0;
    }
  for (int i = 0; i < MAX_LOCKS; ++i) {
    if (flock_table[i].desc != nullptr)
      continue;
    flock_table[i].path = str_dup(path);
    if (flock_table[i].path == nullptr)
      return ENOMEM;
    flock_table[i].desc = desc;
    flock_table[i].type = type;
    return 0;
  }
  return ENOLCK;
}

ErrorOr<int> fd_alloc_socket(uintptr_t sock, bool nonblock) {
  int fd = alloc_fd();
  if (fd < 0)
    return Error(EMFILE);
  clear_entry(fd_table[fd]);
  fd_table[fd].kind = FdKind::SOCKET;
  fd_table[fd].sock = sock;
  fd_table[fd].flags = O_RDWR_V | (nonblock ? O_NONBLOCK_V : 0);
  fd_table[fd].nonblock = nonblock;
  fd_table[fd].readable = true;
  fd_table[fd].writable = true;
  return fd;
}

ErrorOr<uintptr_t> fd_socket(int fd) {
  if (!fd_is_open(fd))
    return Error(EBADF);
  if (fd_table[fd].kind != FdKind::SOCKET)
    return Error(ENOTSOCK);
  return fd_table[fd].sock;
}

void fd_mark_shutdown(int fd, int how) {
  if (!fd_is_open(fd) || fd_table[fd].kind != FdKind::SOCKET)
    return;
  if (how == 0 || how == 2) // SHUT_RD / SHUT_RDWR
    fd_table[fd].shutdown_rd = true;
  if (how == 1 || how == 2) // SHUT_WR / SHUT_RDWR
    fd_table[fd].shutdown_wr = true;
}

bool fd_shutdown_rd(int fd) {
  return fd_is_open(fd) && fd_table[fd].kind == FdKind::SOCKET &&
         fd_table[fd].shutdown_rd;
}

bool fd_shutdown_wr(int fd) {
  return fd_is_open(fd) && fd_table[fd].kind == FdKind::SOCKET &&
         fd_table[fd].shutdown_wr;
}

ErrorOr<int> open_dir_fd(const char *resolved) {
  int fd = alloc_fd();
  if (fd < 0)
    return Error(EMFILE);
  char *copy = str_dup(resolved);
  if (copy == nullptr)
    return Error(ENOMEM);
  clear_entry(fd_table[fd]);
  fd_table[fd].kind = FdKind::DIR;
  fd_table[fd].path = copy;
  fd_table[fd].flags = O_RDONLY_V | O_DIRECTORY_V;
  fd_table[fd].readable = true;
  return fd;
}

int detach_dir_fd(int fd, char **path_out) {
  if (!fd_is_open(fd))
    return EBADF;
  if (fd_table[fd].kind != FdKind::DIR)
    return ENOTDIR;
  if (fd_table[fd].refcount != nullptr && *fd_table[fd].refcount > 1) {
    *path_out = str_dup(fd_table[fd].path);
    if (*path_out == nullptr)
      return ENOMEM;
    --(*fd_table[fd].refcount);
    clear_entry(fd_table[fd]);
    return 0;
  }
  *path_out = fd_table[fd].path;
  heap_free(fd_table[fd].refcount);
  clear_entry(fd_table[fd]);
  return 0;
}

int unlink_resolved(const char *resolved) {
  sweep_pending_deletes(false);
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
  if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
    heap_free(wide);
    return EISDIR;
  }
  // POSIX unlink needs a writable directory, not a writable file.
  if ((attrs & FILE_ATTRIBUTE_READONLY) != 0)
    ::SetFileAttributesW(wide, attrs & ~FILE_ATTRIBUTE_READONLY);

  auto *handles =
      static_cast<HANDLE *>(heap_alloc(MAX_FDS * sizeof(HANDLE)));
  size_t handle_count =
      handles != nullptr ? collect_open_handles(resolved, handles, MAX_FDS)
                         : 0;
  if (handle_count > 0) {
    // Held open by us: rename to trash, delete on last close.
    char *trash = nullptr;
    DWORD err = 0;
    heap_free(wide);
    if (move_to_trash(resolved, &trash, &err)) {
      if (!register_pending_delete(trash, handles, handle_count))
        heap_free(trash);
      heap_free(handles);
      return 0;
    }
    wide = resolved_to_utf16(resolved, &error);
    if (wide == nullptr) {
      heap_free(handles);
      return error;
    }
  }

  DWORD err = 0;
  if (delete_wide_retry(wide, &err)) {
    heap_free(wide);
    heap_free(handles);
    return 0;
  }
  heap_free(wide);
  if (is_sharing_error(err)) {
    // Nobody here holds it, yet the FSD counts it busy: the name
    // still goes away now, deletion is deferred to sweeps.
    char *trash = nullptr;
    DWORD trash_err = 0;
    if (move_to_trash(resolved, &trash, &trash_err)) {
      if (!register_pending_delete(trash, nullptr, 0))
        heap_free(trash);
      sweep_pending_deletes(false);
      heap_free(handles);
      return 0;
    }
  }
  heap_free(handles);
  return errno_from_win32(err);
}

int move_file_resolved(const char *old_resolved, const char *new_resolved) {
  int error = 0;
  WCHAR *wide_old = resolved_to_utf16(old_resolved, &error);
  WCHAR *wide_new =
      wide_old != nullptr ? resolved_to_utf16(new_resolved, &error) : nullptr;
  if (wide_old == nullptr || wide_new == nullptr) {
    heap_free(wide_old);
    heap_free(wide_new);
    return error;
  }
  static const DWORD backoff_ms[] = {5, 10, 20, 40, 80, 160, 320, 640};
  DWORD err = 0;
  bool ok = false;
  for (size_t i = 0;; ++i) {
    if (::MoveFileW(wide_old, wide_new)) {
      ok = true;
      break;
    }
    err = ::GetLastError();
    if (!is_sharing_error(err) ||
        i >= sizeof(backoff_ms) / sizeof(backoff_ms[0]))
      break;
    ::Sleep(backoff_ms[i]);
  }
  heap_free(wide_old);
  heap_free(wide_new);
  if (!ok)
    return errno_from_win32(err);
  retarget_fd_paths(old_resolved, new_resolved);
  return 0;
}

int remove_path(const char *path) {
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return error;
  int rc = unlink_resolved(resolved);
  if (rc == EISDIR) {
    // Empty directory: RemoveDirectoryW with the FSD-busy backoff.
    WCHAR *wide = resolved_to_utf16(resolved, &error);
    if (wide == nullptr) {
      heap_free(resolved);
      return error;
    }
    static const DWORD backoff_ms[] = {5, 10, 20, 40, 80, 160, 320, 640};
    rc = EIO;
    for (size_t i = 0;; ++i) {
      if (::RemoveDirectoryW(wide)) {
        rc = 0;
        break;
      }
      DWORD err = ::GetLastError();
      if (!is_sharing_error(err) ||
          i >= sizeof(backoff_ms) / sizeof(backoff_ms[0])) {
        rc = errno_from_win32(err);
        break;
      }
      ::Sleep(backoff_ms[i]);
    }
    heap_free(wide);
  }
  heap_free(resolved);
  return rc;
}

namespace {

int rename_resolved(const char *resolved_old, const char *resolved_new) {
  int error = 0;
  WCHAR *wide_old = resolved_to_utf16(resolved_old, &error);
  WCHAR *wide_new =
      wide_old != nullptr ? resolved_to_utf16(resolved_new, &error) : nullptr;
  if (wide_old == nullptr || wide_new == nullptr) {
    heap_free(wide_old);
    heap_free(wide_new);
    return error;
  }
  bool same = path_equal_ci(resolved_old, resolved_new);
  DWORD old_attrs = ::GetFileAttributesW(wide_old);
  DWORD old_err = ::GetLastError();
  DWORD new_attrs = ::GetFileAttributesW(wide_new);
  bool old_is_file = old_attrs != INVALID_FILE_ATTRIBUTES &&
                     (old_attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
  bool new_is_file = new_attrs != INVALID_FILE_ATTRIBUTES &&
                     (new_attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
  heap_free(wide_old);
  heap_free(wide_new);

  if (same) {
    // Renaming onto itself succeeds (and must not delete it).
    if (old_attrs != INVALID_FILE_ATTRIBUTES)
      return 0;
    return errno_from_win32(old_err);
  }
  if (old_is_file && new_is_file) {
    // Replace: unlink the destination BEFORE any MoveFileW
    // attempt (a failed first MoveFileW poisons the retry on
    // device).  A missing source never reaches here, so the
    // destination survives a doomed rename.
    int rc = unlink_resolved(resolved_new);
    if (rc != 0)
      return rc;
  }
  return move_file_resolved(resolved_old, resolved_new);
}

} // namespace

int rename_path(const char *old_path, const char *new_path) {
  return rename_at(AT_FDCWD_VALUE, old_path, AT_FDCWD_VALUE, new_path);
}

int rename_at(int olddirfd, const char *old_path, int newdirfd,
              const char *new_path) {
  int error = 0;
  char *resolved_old = resolve_at(olddirfd, old_path, &error);
  if (resolved_old == nullptr)
    return error;
  char *resolved_new = resolve_at(newdirfd, new_path, &error);
  if (resolved_new == nullptr) {
    heap_free(resolved_old);
    return error;
  }
  int rc = rename_resolved(resolved_old, resolved_new);
  heap_free(resolved_old);
  heap_free(resolved_new);
  return rc;
}

int stdio_set_file(int fd, const char *path_utf8, int mode) {
  if (fd < 0 || fd > 2)
    return EBADF;
  int flags = mode == 0   ? O_RDONLY_V
              : mode == 2 ? (O_WRONLY_V | O_CREAT_V | O_APPEND_V)
                          : (O_WRONLY_V | O_CREAT_V | O_TRUNC_V);
  auto scratch = fd_open_flags(AT_FDCWD_VALUE, path_utf8, flags);
  if (!scratch.has_value())
    return scratch.error();
  release_slot(fd);
  fd_table[fd] = fd_table[scratch.value()];
  clear_entry(fd_table[scratch.value()]);
  return 0;
}

int access_at(int dirfd, const char *path, int mode) {
  int error = 0;
  char *resolved = resolve_at(dirfd, path, &error);
  if (resolved == nullptr)
    return error;
  if (str_eq(resolved, "/") || str_eq(resolved, "/dev/null") ||
      str_eq(resolved, "/dev/zero")) {
    heap_free(resolved);
    return 0;
  }
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  heap_free(resolved);
  if (wide == nullptr)
    return error;
  DWORD attrs = ::GetFileAttributesW(wide);
  heap_free(wide);
  if (attrs == INVALID_FILE_ATTRIBUTES)
    return last_errno();
  if ((mode & 2) != 0 && (attrs & FILE_ATTRIBUTE_READONLY) != 0 &&
      (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0)
    return EACCES; // W_OK on a read-only file
  return 0;
}

ErrorOr<int> fd_open_debug() {
  int fd = alloc_fd();
  if (fd < 0)
    return Error(EMFILE);
  FdEntry &e = fd_table[fd];
  clear_entry(e);
  e.kind = FdKind::DEBUG_OUT;
  e.flags = O_WRONLY_V;
  e.writable = true;
  return fd;
}

int fd_socket_addref(int fd) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind != FdKind::SOCKET)
    return EBADF;
  if (fd_table[fd].refcount == nullptr) {
    auto *rc = static_cast<int *>(heap_alloc(sizeof(int)));
    if (rc == nullptr)
      return ENOMEM;
    *rc = 1;
    fd_table[fd].refcount = rc;
  }
  ++(*fd_table[fd].refcount);
  return 0;
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
