/*===-- file.c - fd table over WinCE file handles -----------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * POSIX fd layer: internal paths are UTF-8 with '/' separators,
 * converted to UTF-16 with '\\' separators at the CreateFileW
 * boundary. WinCE has no current directory, so one is emulated here
 * (initially the executable's directory, set by crt0 via
 * __wince_libc_init). Relative paths join it; "." and ".." are folded
 * lexically during resolution (Phase 2c), so getcwd always returns a
 * normalised '/'-separated absolute path -- the form std::filesystem
 * (POSIX path parser) expects.
 *
 * Directory fds (open with O_DIRECTORY, or O_RDONLY on a directory,
 * openat, opendir) are path-backed: WinCE gives no usable directory
 * handle through CreateFileW that we rely on, so the fd stores the
 * resolved path and stat/dir operations work from it. read/write on
 * a directory fd fail with EISDIR, lseek with ESPIPE.
 *
 * fd 0 reads EOF and fd 1/2 write to OutputDebugStringW by default
 * (WinCE has no stdio handles; GetStdHandle does not exist here).
 * __wince_stdio_set_file() redirects any of them to a real file, which
 * is the QEMU result-file mechanism.
 *
 * Phase 2c socket layer: FD_SOCKET entries hold a ws2 SOCKET, so
 * sockets are ordinary fds (read/write/close/dup/fcntl/select/poll).
 * The actual ws2 calls live in src/socket.c and are reached through
 * weak hooks, so programs that never open a socket do not pull
 * socket.o -- or a ws2.dll import -- into the link.  A socket fd can
 * only exist when socket.o is linked, so the hooks are non-NULL
 * whenever an FD_SOCKET entry is.
 *
 * dup/dup2/F_DUPFD share the underlying file/socket through a
 * refcount (shared offset for files, one closesocket at the last
 * close for sockets); there is no DuplicateHandle/WSADuplicateSocket
 * to lean on.
 *
 * CE CreateFileW has no FILE_SHARE_DELETE (passing the desktop bit
 * makes every open fail; see crt/wince_api.h), so POSIX unlink of
 * an open file cannot be had from the OS.  It is emulated here:
 * unlink/rename-replace of a file this process holds open renames
 * it into a per-volume trash directory (MoveFileW works on in-use
 * files on CE) and deletes it when the last such handle closes, so
 * the name is gone at once and the fd stays usable, as POSIX (and
 * tmpfile) require.  A DeleteFileW that still fails with a sharing
 * violation -- QEMU posix-run10: remove of a just-renamed file,
 * win32=32, with every handle already closed, so the holder was
 * the FSD itself -- is retried with backoff and then given the
 * same rename-to-trash treatment with deferred deletion, instead
 * of surfacing EBUSY for a name POSIX says is already gone.
 *
 *===----------------------------------------------------------------------===*/

#include "libc_internal.h"

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <unistd.h>

/* Fixed-size fd table.  1024 entries at 40 bytes each is 40 KiB of
 * BSS per program that links file.o; in exchange OPEN_MAX,
 * sysconf(_SC_OPEN_MAX) and FD_SETSIZE (sys/select.h) all agree at
 * 1024, so every fd the table can hand out (0..1023) is selectable
 * and pollable, and interpreters/importers that hold many files
 * open at once do not run dry at 64.  A dynamically grown table was
 * rejected: entries are addressed by raw index everywhere (dup
 * refcounts, path retargeting, socket hooks), OPEN_MAX/sysconf
 * would have to report a moving cap, and realloc would invalidate
 * entry pointers held across calls, for a saving of at most the
 * 40 KiB above.  The table is not the only limit: each FD_FILE
 * also holds a device HANDLE, and if the OS refuses more handles
 * first, CreateFileW fails and the caller sees that errno -- the
 * table never over-promises a slot it cannot represent.  Keep in
 * sync with limits.h (OPEN_MAX) and src/posix.c (sysconf). */
#define MAX_FDS 1024
#define MAX_PATH_UTF8 1024

enum fd_kind {
  FD_FREE = 0,
  FD_FILE,
  FD_DEBUG_OUT,
  FD_NULL_IN,
  FD_DIR,
  FD_SOCKET
};

struct fd_entry {
  enum fd_kind kind;
  HANDLE handle;
  WINCE_SOCKET sock; /* FD_SOCKET only */
  char *path;        /* resolved absolute '/'-path for FD_FILE/FD_DIR */
  int *refcount;     /* shared by dup'd slots; NULL means unshared (1) */
  int flags;         /* open flags / O_RDWR for sockets (F_GETFL) */
  int append;
  int nonblock;
  int readable;
  int writable;
};

/* Weak hooks into src/socket.c (see header comment). */
extern ssize_t __wince_socket_read(WINCE_SOCKET sock, void *buf,
                                   size_t count) __attribute__((weak));
extern ssize_t __wince_socket_write(WINCE_SOCKET sock, const void *buf,
                                    size_t count) __attribute__((weak));
extern int __wince_socket_close(WINCE_SOCKET sock) __attribute__((weak));
extern int __wince_socket_set_nonblock(WINCE_SOCKET sock, int nonblock)
    __attribute__((weak));

static struct fd_entry fd_table[MAX_FDS];
static char *cwd_utf8; /* always absolute, '/'-separated, normalised,
                          no trailing separator except root "/" */

/* Pending trash deletions (unlink emulation, defined below). */
static void pending_delete_handle_closed(HANDLE handle);
static void sweep_pending_deletes(int with_retry);

static char *normalise_absolute(const char *joined);

static void clear_entry(struct fd_entry *e) {
  e->kind = FD_FREE;
  e->handle = NULL;
  e->sock = WINCE_INVALID_SOCKET;
  e->path = NULL;
  e->refcount = NULL;
  e->flags = 0;
  e->append = 0;
  e->nonblock = 0;
  e->readable = 0;
  e->writable = 0;
}

/* Advisory locks, process-local (see <fcntl.h>/<sys/file.h> for
 * the contract and the cross-process gap).  Record locks are keyed
 * by resolved path with POSIX self-semantics; flock locks are keyed
 * by open-file-description identity (the shared refcount block,
 * allocated on first flock so dup shares the lock). */
#define MAX_LOCKS 64
struct rec_lock {
  char *path;
  short type;
  off_t start;
  off_t len; /* 0 = to EOF */
};
static struct rec_lock rec_locks[MAX_LOCKS];
struct flock_entry {
  void *desc; /* refcount block of the owning description */
  char *path;
  int type; /* LOCK_SH / LOCK_EX */
};
static struct flock_entry flock_table[MAX_LOCKS];

static void drop_rec_locks(const char *path) {
  if (path == NULL)
    return;
  for (int i = 0; i < MAX_LOCKS; ++i)
    if (rec_locks[i].path != NULL && strcmp(rec_locks[i].path, path) == 0) {
      free(rec_locks[i].path);
      rec_locks[i].path = NULL;
    }
}

static void drop_flocks(void *desc) {
  if (desc == NULL)
    return;
  for (int i = 0; i < MAX_LOCKS; ++i)
    if (flock_table[i].desc == desc) {
      free(flock_table[i].path);
      flock_table[i].path = NULL;
      flock_table[i].desc = NULL;
    }
}

/* Release one fd slot: drop a refcount reference and close the
 * underlying file/socket only when the last reference goes away.
 * Returns 0 or -1 with errno set (slot is freed either way). */
static int release_slot(int fd) {
  struct fd_entry *e = &fd_table[fd];
  /* POSIX: closing any fd for a file drops the process's record
   * locks on it, even if other fds for it remain open. */
  drop_rec_locks(e->path);
  if (e->refcount != NULL && --(*e->refcount) > 0) {
    clear_entry(e);
    return 0;
  }
  int rc = 0;
  if (e->kind == FD_FILE && e->handle != NULL) {
    HANDLE handle = e->handle;
    if (!CloseHandle(handle))
      rc = __wince_set_errno_from_last_error();
    /* If this handle was keeping an unlinked file alive in the
     * trash, its close may be the one that lets it be deleted. */
    pending_delete_handle_closed(handle);
  } else if (e->kind == FD_SOCKET && __wince_socket_close != NULL) {
    rc = __wince_socket_close(e->sock);
  }
  /* Last reference to the description: its flock goes away. */
  drop_flocks(e->refcount);
  free(e->path);
  free(e->refcount);
  clear_entry(e);
  return rc;
}

void __wince_fd_init(const char *module_path_utf8) {
  for (int i = 0; i < MAX_FDS; ++i)
    clear_entry(&fd_table[i]);
  fd_table[0].kind = FD_NULL_IN;
  fd_table[0].readable = 1;
  fd_table[0].flags = O_RDONLY;
  fd_table[1].kind = FD_DEBUG_OUT;
  fd_table[1].writable = 1;
  fd_table[1].flags = O_WRONLY;
  fd_table[2].kind = FD_DEBUG_OUT;
  fd_table[2].writable = 1;
  fd_table[2].flags = O_WRONLY;

  free(cwd_utf8);
  cwd_utf8 = NULL;
  if (module_path_utf8 != NULL && module_path_utf8[0] != '\0') {
    const char *slash = strrchr(module_path_utf8, '\\');
    const char *fwd = strrchr(module_path_utf8, '/');
    if (fwd != NULL && (slash == NULL || fwd > slash))
      slash = fwd;
    if (slash != NULL && slash != module_path_utf8) {
      size_t len = (size_t)(slash - module_path_utf8);
      char *dir = (char *)malloc(len + 1);
      if (dir != NULL) {
        memcpy(dir, module_path_utf8, len);
        dir[len] = '\0';
        cwd_utf8 = normalise_absolute(dir);
        free(dir);
      }
    }
  }
  if (cwd_utf8 == NULL)
    cwd_utf8 = strdup("/");
}

void __wince_fd_fini(void) {
  for (int i = 0; i < MAX_FDS; ++i)
    if (fd_table[i].kind != FD_FREE)
      release_slot(i);
  /* Last chance for deferred trash deletions. */
  sweep_pending_deletes(1);
}

/* Fold "." / ".." / duplicate separators in an absolute path.
 * Input separators may be '/' or '\\'; output uses '/'. */
static char *normalise_absolute(const char *joined) {
  size_t len = strlen(joined);
  if (len + 1 > MAX_PATH_UTF8) {
    errno = ENAMETOOLONG;
    return NULL;
  }
  char work[MAX_PATH_UTF8];
  memcpy(work, joined, len + 1);
  for (size_t i = 0; i < len; ++i)
    if (work[i] == '\\')
      work[i] = '/';

  /* Component stack over work (pointers into it, NUL-split). */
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
    if (strcmp(start, ".") == 0)
      continue;
    if (strcmp(start, "..") == 0) {
      if (ncomp > 0)
        --ncomp;
      continue;
    }
    if (ncomp >= sizeof(comp) / sizeof(comp[0])) {
      errno = ENAMETOOLONG;
      return NULL;
    }
    comp[ncomp++] = start;
  }

  size_t out_len = 1; /* leading '/' */
  for (size_t i = 0; i < ncomp; ++i)
    out_len += strlen(comp[i]) + 1;
  char *out = (char *)malloc(out_len + 1);
  if (out == NULL) {
    errno = ENOMEM;
    return NULL;
  }
  char *w = out;
  *w++ = '/';
  for (size_t i = 0; i < ncomp; ++i) {
    if (i > 0)
      *w++ = '/';
    size_t clen = strlen(comp[i]);
    memcpy(w, comp[i], clen);
    w += clen;
  }
  *w = '\0';
  return out;
}

char *__wince_resolve_path(const char *path_utf8) {
  if (path_utf8 == NULL || path_utf8[0] == '\0') {
    errno = ENOENT;
    return NULL;
  }
  if (path_utf8[0] == '/' || path_utf8[0] == '\\')
    return normalise_absolute(path_utf8);
  const char *base = cwd_utf8 != NULL ? cwd_utf8 : "/";
  char joined[MAX_PATH_UTF8];
  size_t blen = strlen(base), plen = strlen(path_utf8);
  if (blen + 1 + plen + 1 > sizeof(joined)) {
    errno = ENAMETOOLONG;
    return NULL;
  }
  memcpy(joined, base, blen);
  joined[blen] = '/';
  memcpy(joined + blen + 1, path_utf8, plen + 1);
  return normalise_absolute(joined);
}

char *__wince_resolve_at(int dirfd, const char *path_utf8) {
  if (path_utf8 == NULL || path_utf8[0] == '\0') {
    errno = ENOENT;
    return NULL;
  }
  if (dirfd == AT_FDCWD || path_utf8[0] == '/' || path_utf8[0] == '\\')
    return __wince_resolve_path(path_utf8);
  if (dirfd < 0 || dirfd >= MAX_FDS || fd_table[dirfd].kind == FD_FREE) {
    errno = EBADF;
    return NULL;
  }
  if (fd_table[dirfd].kind != FD_DIR || fd_table[dirfd].path == NULL) {
    errno = ENOTDIR;
    return NULL;
  }
  char joined[MAX_PATH_UTF8];
  const char *base = fd_table[dirfd].path;
  size_t blen = strlen(base), plen = strlen(path_utf8);
  if (blen + 1 + plen + 1 > sizeof(joined)) {
    errno = ENAMETOOLONG;
    return NULL;
  }
  memcpy(joined, base, blen);
  joined[blen] = '/';
  memcpy(joined + blen + 1, path_utf8, plen + 1);
  return normalise_absolute(joined);
}

uint16_t *__wince_resolved_to_utf16(const char *resolved_utf8) {
  char slashed[MAX_PATH_UTF8];
  size_t len = strlen(resolved_utf8);
  if (len + 1 > sizeof(slashed)) {
    errno = ENAMETOOLONG;
    return NULL;
  }
  memcpy(slashed, resolved_utf8, len + 1);
  for (size_t i = 0; i < len; ++i)
    if (slashed[i] == '/')
      slashed[i] = '\\';
  size_t units = __wince_utf8_to_utf16_len(slashed);
  uint16_t *wide = (uint16_t *)malloc((units + 1) * sizeof(uint16_t));
  if (wide == NULL) {
    errno = ENOMEM;
    return NULL;
  }
  __wince_utf8_to_utf16(wide, units + 1, slashed);
  return wide;
}

uint16_t *__wince_path_to_utf16(const char *path_utf8) {
  char *resolved = __wince_resolve_path(path_utf8);
  if (resolved == NULL)
    return NULL;
  uint16_t *wide = __wince_resolved_to_utf16(resolved);
  free(resolved);
  return wide;
}

/* --- unlink/rename semantics without FILE_SHARE_DELETE ---
 *
 * See the header comment.  A pending_delete is a file that has been
 * renamed into the trash directory because it could not be deleted
 * under its real name (held open by this process, or the FSD still
 * counted it busy after a rename).  It is deleted for real once
 * every handle that was open at unlink time has closed -- or at
 * once, for the no-handle case, as soon as the FSD lets go. */

struct pending_delete {
  char *trash_path;   /* resolved '/'-path inside the trash dir */
  HANDLE *handles;    /* distinct handles open at unlink time */
  size_t handle_count;
  struct pending_delete *next;
};

static struct pending_delete *pending_deletes;
static unsigned trash_counter;

/* The volume is case-insensitive; compare ASCII-folded. */
static int path_equal_ci(const char *a, const char *b) {
  for (;; ++a, ++b) {
    unsigned char ca = (unsigned char)*a, cb = (unsigned char)*b;
    if (ca >= 'A' && ca <= 'Z')
      ca = (unsigned char)(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z')
      cb = (unsigned char)(cb - 'A' + 'a');
    if (ca != cb)
      return 0;
    if (ca == '\0')
      return 1;
  }
}

static int is_sharing_error(DWORD err) {
  return err == WINCE_ERROR_SHARING_VIOLATION ||
         err == WINCE_ERROR_LOCK_VIOLATION;
}

/* DeleteFileW, retrying a sharing/lock violation with backoff
 * (total ~1.3s).  The posix-run10 holder was gone-or-transient
 * FSD state, not a handle of ours; a genuinely locked file costs
 * the backoff once and then gets the trash treatment from the
 * caller.  Returns 1 on success, 0 with *err_out set otherwise. */
static int delete_wide_retry(const uint16_t *wide, DWORD *err_out) {
  static const DWORD backoff_ms[] = {5, 10, 20, 40, 80, 160, 320, 640};
  for (size_t i = 0;; ++i) {
    if (DeleteFileW(wide))
      return 1;
    DWORD err = GetLastError();
    if (!is_sharing_error(err) ||
        i >= sizeof(backoff_ms) / sizeof(backoff_ms[0])) {
      *err_out = err;
      return 0;
    }
    Sleep(backoff_ms[i]);
  }
}

static int delete_resolved_retry(const char *resolved, int with_retry) {
  uint16_t *wide = __wince_resolved_to_utf16(resolved);
  if (wide == NULL)
    return 0;
  DWORD err = 0;
  int ok;
  if (with_retry) {
    ok = delete_wide_retry(wide, &err);
  } else {
    ok = DeleteFileW(wide) != 0;
    err = GetLastError();
  }
  free(wide);
  /* Already gone is as good as deleted for trash bookkeeping. */
  return ok || err == WINCE_ERROR_FILE_NOT_FOUND ||
         err == WINCE_ERROR_PATH_NOT_FOUND;
}

static void sweep_pending_deletes(int with_retry) {
  struct pending_delete **link = &pending_deletes;
  while (*link != NULL) {
    struct pending_delete *entry = *link;
    if (entry->handle_count == 0 &&
        delete_resolved_retry(entry->trash_path, with_retry)) {
      *link = entry->next;
      free(entry->trash_path);
      free(entry->handles);
      free(entry);
    } else {
      link = &entry->next;
    }
  }
}

static void pending_delete_handle_closed(HANDLE handle) {
  for (struct pending_delete *entry = pending_deletes; entry != NULL;
       entry = entry->next) {
    for (size_t i = 0; i < entry->handle_count; ++i) {
      if (entry->handles[i] == handle) {
        entry->handles[i] = entry->handles[--entry->handle_count];
        break;
      }
    }
  }
  /* A close may have been the last thing keeping a trash file
   * busy; try now (no backoff -- fini and later unlinks sweep
   * again with retry). */
  sweep_pending_deletes(0);
}

/* Trash directory at the root of the file's volume: the first path
 * component is the volume on CE ("/Storage Card/..."), so the
 * rename stays on one volume, and the file leaves its directory at
 * once -- a following rmdir of that directory is not blocked by a
 * deferred deletion.  For a file in the root store ("/name") the
 * trash is "/.wince-trash".  The directory is created on demand
 * and left behind (empty) for reuse. */
static char *make_trash_path(const char *resolved) {
  const char *base = strrchr(resolved, '/');
  base = base != NULL ? base + 1 : resolved;
  if (base[0] == '\0')
    return NULL;

  char dir[MAX_PATH_UTF8];
  const char *second = strchr(resolved + 1, '/');
  if (second == NULL) {
    strcpy(dir, "/.wince-trash");
  } else {
    size_t volume_len = (size_t)(second - resolved); /* "/Storage Card" */
    if (volume_len + sizeof("/.wince-trash") > sizeof(dir))
      return NULL;
    memcpy(dir, resolved, volume_len);
    strcpy(dir + volume_len, "/.wince-trash");
  }
  uint16_t *wide_dir = __wince_resolved_to_utf16(dir);
  if (wide_dir == NULL)
    return NULL;
  CreateDirectoryW(wide_dir, NULL); /* exists is fine */
  free(wide_dir);

  for (int attempt = 0; attempt < 64; ++attempt) {
    char candidate[MAX_PATH_UTF8];
    int len = snprintf(candidate, sizeof(candidate), "%s/%s.%lu.%u", dir,
                       base, (unsigned long)GetTickCount(),
                       trash_counter++);
    if (len < 0 || (size_t)len >= sizeof(candidate))
      return NULL;
    uint16_t *wide = __wince_resolved_to_utf16(candidate);
    if (wide == NULL)
      return NULL;
    DWORD attrs = GetFileAttributesW(wide);
    free(wide);
    if (attrs == WINCE_INVALID_FILE_ATTRIBUTES)
      return strdup(candidate);
  }
  return NULL;
}

/* Move `resolved` into the trash.  On success *trash_out is a
 * malloc'd resolved path; on failure returns 0 with *err_out set.
 * MoveFileW on CE moves in-use files (that is the documented way
 * to replace a running driver), which is what makes unlink of an
 * open file emulatable at all. */
static int move_to_trash(const char *resolved, char **trash_out,
                         DWORD *err_out) {
  char *trash = make_trash_path(resolved);
  if (trash == NULL) {
    *err_out = WINCE_ERROR_NOT_ENOUGH_MEMORY;
    return 0;
  }
  uint16_t *wide_old = __wince_resolved_to_utf16(resolved);
  uint16_t *wide_new =
      wide_old != NULL ? __wince_resolved_to_utf16(trash) : NULL;
  if (wide_old == NULL || wide_new == NULL) {
    free(wide_old);
    free(wide_new);
    free(trash);
    *err_out = WINCE_ERROR_NOT_ENOUGH_MEMORY;
    return 0;
  }
  static const DWORD backoff_ms[] = {5, 10, 20, 40, 80};
  int ok = 0;
  DWORD err = 0;
  for (size_t i = 0;; ++i) {
    if (MoveFileW(wide_old, wide_new)) {
      ok = 1;
      break;
    }
    err = GetLastError();
    if (!is_sharing_error(err) ||
        i >= sizeof(backoff_ms) / sizeof(backoff_ms[0]))
      break;
    Sleep(backoff_ms[i]);
  }
  free(wide_old);
  free(wide_new);
  if (!ok) {
    free(trash);
    *err_out = err;
    return 0;
  }
  *trash_out = trash;
  return 1;
}

/* Distinct handles this process holds open on `resolved`. */
static size_t collect_open_handles(const char *resolved, HANDLE *out,
                                   size_t cap) {
  size_t count = 0;
  for (int i = 0; i < MAX_FDS; ++i) {
    if (fd_table[i].kind != FD_FILE || fd_table[i].path == NULL ||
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

static int register_pending_delete(char *trash_path, const HANDLE *handles,
                                   size_t handle_count) {
  struct pending_delete *entry =
      (struct pending_delete *)malloc(sizeof(*entry));
  if (entry == NULL)
    return 0;
  entry->handles = NULL;
  if (handle_count > 0) {
    entry->handles =
        (HANDLE *)malloc(handle_count * sizeof(HANDLE));
    if (entry->handles == NULL) {
      free(entry);
      return 0;
    }
    memcpy(entry->handles, handles, handle_count * sizeof(HANDLE));
  }
  entry->trash_path = trash_path;
  entry->handle_count = handle_count;
  entry->next = pending_deletes;
  pending_deletes = entry;
  return 1;
}

/* POSIX unlink of an already-resolved path (see header comment).
 * Returns 0, or -1 with errno set. */
int __wince_unlink_resolved(const char *resolved) {
  sweep_pending_deletes(0);

  uint16_t *wide = __wince_resolved_to_utf16(resolved);
  if (wide == NULL)
    return -1;
  DWORD attrs = GetFileAttributesW(wide);
  if (attrs == WINCE_INVALID_FILE_ATTRIBUTES) {
    int rc = __wince_set_errno_from_last_error();
    free(wide);
    return rc;
  }
  if (attrs & WINCE_FILE_ATTRIBUTE_DIRECTORY) {
    free(wide);
    errno = EISDIR;
    return -1;
  }
  /* POSIX unlink needs a writable directory, not a writable file:
   * clear the read-only attribute so DeleteFileW will take it. */
  if (attrs & WINCE_FILE_ATTRIBUTE_READONLY)
    SetFileAttributesW(wide, attrs & ~WINCE_FILE_ATTRIBUTE_READONLY);

  /* Heap, not stack: MAX_FDS handles would be 4 KiB of stack in a
   * call chain that may already be deep (interpreter unlink).  On
   * OOM the count stays 0 and DeleteFileW below reports the sharing
   * violation honestly instead of the trash path. */
  HANDLE *handles =
      (HANDLE *)malloc(MAX_FDS * sizeof(HANDLE));
  size_t handle_count =
      handles != NULL ? collect_open_handles(resolved, handles, MAX_FDS)
                      : 0;
  if (handle_count > 0) {
    /* Held open by us: DeleteFileW would fail with a sharing
     * violation (no FILE_SHARE_DELETE on CE) and closing the fds
     * would break the POSIX contract that they stay usable.
     * Rename to trash instead; delete on last close. */
    char *trash = NULL;
    DWORD err = 0;
    free(wide);
    if (move_to_trash(resolved, &trash, &err)) {
      /* Name is gone: success even if bookkeeping allocation
       * fails and the trash copy is orphaned. */
      if (!register_pending_delete(trash, handles, handle_count))
        free(trash);
      free(handles);
      return 0;
    }
    /* Trash unavailable: fall through and let DeleteFileW report
     * the sharing violation honestly. */
    wide = __wince_resolved_to_utf16(resolved);
    if (wide == NULL) {
      free(handles);
      return -1;
    }
  }

  DWORD err = 0;
  if (delete_wide_retry(wide, &err)) {
    free(wide);
    free(handles);
    return 0;
  }
  free(wide);
  if (is_sharing_error(err)) {
    /* Nobody here holds it, yet the FSD counts it busy (the
     * posix-run10 rename-destination case).  The name can still
     * be made to go away now; deletion is deferred to the sweeps
     * in later unlinks and at fini. */
    char *trash = NULL;
    DWORD trash_err = 0;
    if (move_to_trash(resolved, &trash, &trash_err)) {
      if (!register_pending_delete(trash, NULL, 0))
        free(trash);
      sweep_pending_deletes(0);
      free(handles);
      return 0;
    }
  }
  free(handles);
  errno = __wince_errno_from_win32(err);
  return -1;
}

/* Point open fd slots at the new name after a rename, so
 * path-backed operations (fchmod, futimens, fstat fallback) follow
 * the file.  dup'd slots share one path allocation; retarget each
 * allocation once. */
static void retarget_fd_paths(const char *old_resolved,
                              const char *new_resolved) {
  size_t old_len = strlen(old_resolved);
  /* Heap, not stack (2 x MAX_FDS pointers = 8 KiB).  On OOM keep
   * the stale paths, as the per-entry OOM path below already does,
   * rather than fail the rename that already happened. */
  char **seen_old = (char **)malloc(MAX_FDS * sizeof(char *));
  char **seen_new = (char **)malloc(MAX_FDS * sizeof(char *));
  if (seen_old == NULL || seen_new == NULL) {
    free(seen_old);
    free(seen_new);
    return;
  }
  size_t seen_count = 0;
  for (int i = 0; i < MAX_FDS; ++i) {
    char *path = fd_table[i].path;
    if (path == NULL ||
        (fd_table[i].kind != FD_FILE && fd_table[i].kind != FD_DIR))
      continue;
    size_t j = 0;
    while (j < seen_count && seen_old[j] != path)
      ++j;
    if (j < seen_count) {
      fd_table[i].path = seen_new[j];
      continue;
    }
    /* Exact match, or under a renamed directory. */
    int under = 0;
    for (size_t k = 0; k < old_len; ++k) {
      unsigned char ca = (unsigned char)path[k];
      unsigned char cb = (unsigned char)old_resolved[k];
      if (ca >= 'A' && ca <= 'Z')
        ca = (unsigned char)(ca - 'A' + 'a');
      if (cb >= 'A' && cb <= 'Z')
        cb = (unsigned char)(cb - 'A' + 'a');
      if (ca != cb)
        break;
      if (k + 1 == old_len)
        under = path[old_len] == '\0' || path[old_len] == '/';
    }
    if (!under)
      continue;
    size_t suffix_len = strlen(path + old_len);
    char *fresh = (char *)malloc(strlen(new_resolved) + suffix_len + 1);
    if (fresh == NULL)
      continue; /* keep the stale path rather than fail the rename */
    strcpy(fresh, new_resolved);
    strcpy(fresh + strlen(new_resolved), path + old_len);
    seen_old[seen_count] = path;
    seen_new[seen_count] = fresh;
    ++seen_count;
    fd_table[i].path = fresh;
    free(path);
  }
  free(seen_old);
  free(seen_new);
}

/* MoveFileW of already-resolved paths, with sharing-violation
 * backoff and fd-path retargeting.  Returns 0, or -1 with errno. */
int __wince_move_file_resolved(const char *old_resolved,
                               const char *new_resolved) {
  uint16_t *wide_old = __wince_resolved_to_utf16(old_resolved);
  uint16_t *wide_new =
      wide_old != NULL ? __wince_resolved_to_utf16(new_resolved) : NULL;
  if (wide_old == NULL || wide_new == NULL) {
    int saved = errno;
    free(wide_old);
    free(wide_new);
    errno = saved;
    return -1;
  }
  static const DWORD backoff_ms[] = {5, 10, 20, 40, 80, 160, 320, 640};
  DWORD err = 0;
  int ok = 0;
  for (size_t i = 0;; ++i) {
    if (MoveFileW(wide_old, wide_new)) {
      ok = 1;
      break;
    }
    err = GetLastError();
    if (!is_sharing_error(err) ||
        i >= sizeof(backoff_ms) / sizeof(backoff_ms[0]))
      break;
    Sleep(backoff_ms[i]);
  }
  free(wide_old);
  free(wide_new);
  if (!ok) {
    errno = __wince_errno_from_win32(err);
    return -1;
  }
  retarget_fd_paths(old_resolved, new_resolved);
  return 0;
}

static int alloc_fd(void) {
  for (int i = 0; i < MAX_FDS; ++i)
    if (fd_table[i].kind == FD_FREE)
      return i;
  errno = EMFILE;
  return -1;
}

int __wince_fd_kind(int fd) {
  if (fd < 0 || fd >= MAX_FDS)
    return WINCE_FD_FREE;
  return (int)fd_table[fd].kind;
}

HANDLE __wince_fd_handle(int fd) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind != FD_FILE)
    return NULL;
  return fd_table[fd].handle;
}

const char *__wince_fd_path(int fd) {
  if (fd < 0 || fd >= MAX_FDS)
    return NULL;
  return fd_table[fd].path;
}

int __wince_fd_alloc_socket(WINCE_SOCKET sock, int nonblock) {
  int fd = alloc_fd();
  if (fd < 0)
    return -1;
  clear_entry(&fd_table[fd]);
  fd_table[fd].kind = FD_SOCKET;
  fd_table[fd].sock = sock;
  fd_table[fd].flags = O_RDWR | (nonblock ? O_NONBLOCK : 0);
  fd_table[fd].nonblock = nonblock != 0;
  fd_table[fd].readable = 1;
  fd_table[fd].writable = 1;
  return fd;
}

int __wince_fd_socket(int fd, WINCE_SOCKET *sock_out) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FD_FREE) {
    errno = EBADF;
    return -1;
  }
  if (fd_table[fd].kind != FD_SOCKET) {
    errno = ENOTSOCK;
    return -1;
  }
  *sock_out = fd_table[fd].sock;
  return 0;
}

int __wince_fd_nonblock(int fd) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FD_FREE) {
    errno = EBADF;
    return -1;
  }
  return fd_table[fd].nonblock;
}

int __wince_fd_set_nonblock(int fd, int nonblock) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FD_FREE) {
    errno = EBADF;
    return -1;
  }
  /* File status flags are shared across dup'd slots: update every
   * slot sharing this refcount, not just the one named. */
  for (int i = 0; i < MAX_FDS; ++i) {
    if (fd_table[i].kind == FD_FREE)
      continue;
    if (i != fd &&
        (fd_table[fd].refcount == NULL ||
         fd_table[i].refcount != fd_table[fd].refcount))
      continue;
    fd_table[i].nonblock = nonblock != 0;
    if (nonblock)
      fd_table[i].flags |= O_NONBLOCK;
    else
      fd_table[i].flags &= ~O_NONBLOCK;
  }
  return 0;
}


int __wince_open_dir_fd(const char *resolved_utf8) {
  int fd = alloc_fd();
  if (fd < 0)
    return -1;
  char *copy = strdup(resolved_utf8);
  if (copy == NULL) {
    errno = ENOMEM;
    return -1;
  }
  clear_entry(&fd_table[fd]);
  fd_table[fd].kind = FD_DIR;
  fd_table[fd].path = copy;
  fd_table[fd].flags = O_RDONLY | O_DIRECTORY;
  fd_table[fd].readable = 1;
  fd_table[fd].writable = 0;
  return fd;
}

int __wince_fd_detach_dir(int fd, char **path_out) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FD_FREE) {
    errno = EBADF;
    return -1;
  }
  if (fd_table[fd].kind != FD_DIR) {
    errno = ENOTDIR;
    return -1;
  }
  if (fd_table[fd].refcount != NULL && *fd_table[fd].refcount > 1) {
    /* dup'd directory fd: the other slot keeps the path, hand the
     * caller a copy and drop this slot's reference. */
    *path_out = strdup(fd_table[fd].path);
    if (*path_out == NULL) {
      errno = ENOMEM;
      return -1;
    }
    --(*fd_table[fd].refcount);
    clear_entry(&fd_table[fd]);
    return 0;
  }
  *path_out = fd_table[fd].path;
  free(fd_table[fd].refcount);
  clear_entry(&fd_table[fd]);
  return 0;
}

/* Open an already-resolved path.  Takes ownership of `resolved`
 * only on success (stored in the fd entry). */
static int open_resolved(char *resolved, int flags) {
  uint16_t *wide = __wince_resolved_to_utf16(resolved);
  if (wide == NULL)
    return -1;
  DWORD attrs = GetFileAttributesW(wide);
  int exists = attrs != WINCE_INVALID_FILE_ATTRIBUTES;
  int is_dir = exists && (attrs & WINCE_FILE_ATTRIBUTE_DIRECTORY) != 0;
  if (strcmp(resolved, "/") == 0) {
    exists = 1;
    is_dir = 1;
  }

  if (is_dir) {
    free(wide);
    if ((flags & O_ACCMODE) != O_RDONLY || (flags & O_TRUNC)) {
      errno = EISDIR;
      return -1;
    }
    if ((flags & (O_CREAT | O_EXCL)) == (O_CREAT | O_EXCL)) {
      errno = EEXIST;
      return -1;
    }
    int fd = __wince_open_dir_fd(resolved);
    if (fd >= 0) {
      fd_table[fd].flags = flags;
      fd_table[fd].nonblock = (flags & O_NONBLOCK) != 0;
      free(resolved);
    }
    return fd;
  }
  if (flags & O_DIRECTORY) {
    free(wide);
    errno = exists ? ENOTDIR : ENOENT;
    return -1;
  }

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
                         WINCE_FILE_SHARE_RW,
                         NULL, disposition, WINCE_FILE_ATTRIBUTE_NORMAL,
                         NULL);
  free(wide);
  if (h == WINCE_INVALID_HANDLE_VALUE)
    return __wince_set_errno_from_last_error();
  int fd = alloc_fd();
  if (fd < 0) {
    CloseHandle(h);
    return -1;
  }
  clear_entry(&fd_table[fd]);
  fd_table[fd].kind = FD_FILE;
  fd_table[fd].handle = h;
  fd_table[fd].path = resolved;
  fd_table[fd].flags = flags;
  fd_table[fd].nonblock = (flags & O_NONBLOCK) != 0;
  fd_table[fd].append = (flags & O_APPEND) != 0;
  fd_table[fd].readable = (flags & O_ACCMODE) != O_WRONLY;
  fd_table[fd].writable = (flags & O_ACCMODE) != O_RDONLY;
  if (fd_table[fd].append)
    SetFilePointer(h, 0, NULL, WINCE_FILE_END);
  return fd;
}

int open(const char *path, int flags, ...) {
  char *resolved = __wince_resolve_path(path);
  if (resolved == NULL)
    return -1;
  int fd = open_resolved(resolved, flags);
  if (fd < 0)
    free(resolved);
  return fd;
}

int openat(int dirfd, const char *path, int flags, ...) {
  char *resolved = __wince_resolve_at(dirfd, path);
  if (resolved == NULL)
    return -1;
  int fd = open_resolved(resolved, flags);
  if (fd < 0)
    free(resolved);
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
  char *resolved = __wince_resolve_path(path_utf8);
  if (resolved == NULL)
    return -1;
  /* Open into a scratch slot first so a failure leaves stdio intact,
   * then move the entry onto the stdio slot. */
  int scratch = open_resolved(resolved, flags);
  if (scratch < 0) {
    free(resolved);
    return -1;
  }
  release_slot(fd);
  fd_table[fd] = fd_table[scratch];
  clear_entry(&fd_table[scratch]);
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
  if (fd_table[fd].kind == FD_DIR) {
    errno = EISDIR;
    return -1;
  }
  if (fd_table[fd].kind == FD_SOCKET) {
    if (__wince_socket_read == NULL) {
      errno = EBADF;
      return -1;
    }
    return __wince_socket_read(fd_table[fd].sock, buf, count);
  }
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
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FD_FREE) {
    errno = EBADF;
    return -1;
  }
  if (fd_table[fd].kind == FD_DIR) {
    errno = EISDIR;
    return -1;
  }
  if (!fd_table[fd].writable) {
    errno = EBADF;
    return -1;
  }
  if (fd_table[fd].kind == FD_SOCKET) {
    if (__wince_socket_write == NULL) {
      errno = EBADF;
      return -1;
    }
    return __wince_socket_write(fd_table[fd].sock, buf, count);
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

/* pread/pwrite: positioned I/O on regular files.  The device has
 * no overlapped/positioned file call in the imported surface, so
 * these save the shared offset, seek, transfer and restore.  That
 * is exact for a single thread and for dup'd slots used from one
 * thread at a time; it is NOT atomic against another thread moving
 * the same description's offset concurrently (the fd layer has no
 * per-description lock to make it so, and read/write/lseek have
 * the same property).  Non-seekable fds (sockets, debug output,
 * stdin) fail with ESPIPE, directories with EISDIR, as POSIX
 * requires.  O_APPEND pwrite appends at end-of-file regardless of
 * offset (Linux/POSIX.1-2024 semantics); pread ignores O_APPEND. */
static int positioned_fd_ok(int fd, int for_write) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FD_FREE ||
      (for_write ? !fd_table[fd].writable : !fd_table[fd].readable)) {
    errno = EBADF;
    return 0;
  }
  if (fd_table[fd].kind == FD_DIR) {
    errno = EISDIR;
    return 0;
  }
  if (fd_table[fd].kind != FD_FILE) {
    errno = ESPIPE;
    return 0;
  }
  return 1;
}

ssize_t pread(int fd, void *buf, size_t count, off_t offset) {
  if (!positioned_fd_ok(fd, 0))
    return -1;
  if (offset < 0) {
    errno = EINVAL;
    return -1;
  }
  off_t saved = lseek(fd, 0, SEEK_CUR);
  if (saved < 0)
    return -1;
  if (lseek(fd, offset, SEEK_SET) < 0)
    return -1;
  ssize_t rc = read(fd, buf, count);
  int saved_errno = errno;
  (void)lseek(fd, saved, SEEK_SET); /* restore even on read error */
  errno = saved_errno;
  return rc;
}

ssize_t pwrite(int fd, const void *buf, size_t count, off_t offset) {
  if (!positioned_fd_ok(fd, 1))
    return -1;
  if (offset < 0) {
    errno = EINVAL;
    return -1;
  }
  if (fd_table[fd].append)
    return write(fd, buf, count); /* appends; offset ignored */
  off_t saved = lseek(fd, 0, SEEK_CUR);
  if (saved < 0)
    return -1;
  if (lseek(fd, offset, SEEK_SET) < 0)
    return -1;
  ssize_t rc = write(fd, buf, count);
  int saved_errno = errno;
  (void)lseek(fd, saved, SEEK_SET);
  errno = saved_errno;
  return rc;
}

/* readv/writev live here, not in socket.c, so a file-only program
 * does not pull socket.o (and a ws2 import) into the link just to
 * gather/scatter; read/write above already dispatch socket fds
 * through the weak hooks.  Validation matches sendmsg/recvmsg
 * (src/socket.c iov_total): iovcnt in [0, IOV_MAX], no NULL base
 * with nonzero length, total capped at 1 GiB. */
static int iov_ok(const struct iovec *iov, int iovcnt) {
  if (iovcnt < 0 || iovcnt > 1024 || (iovcnt > 0 && iov == NULL)) {
    errno = EINVAL;
    return 0;
  }
  size_t total = 0;
  for (int i = 0; i < iovcnt; ++i) {
    if (iov[i].iov_base == NULL && iov[i].iov_len != 0) {
      errno = EFAULT;
      return 0;
    }
    total += iov[i].iov_len;
    if (total > 0x40000000u) {
      errno = EMSGSIZE;
      return 0;
    }
  }
  return 1;
}

ssize_t readv(int fd, const struct iovec *iov, int iovcnt) {
  if (!iov_ok(iov, iovcnt))
    return -1;
  size_t done = 0;
  for (int i = 0; i < iovcnt; ++i) {
    if (iov[i].iov_len == 0)
      continue;
    ssize_t rc = read(fd, iov[i].iov_base, iov[i].iov_len);
    if (rc < 0)
      return done > 0 ? (ssize_t)done : -1;
    done += (size_t)rc;
    if ((size_t)rc < iov[i].iov_len)
      break; /* EOF or short read: stop, as one readv would */
  }
  return (ssize_t)done;
}

ssize_t writev(int fd, const struct iovec *iov, int iovcnt) {
  if (!iov_ok(iov, iovcnt))
    return -1;
  size_t done = 0;
  for (int i = 0; i < iovcnt; ++i) {
    if (iov[i].iov_len == 0)
      continue;
    ssize_t rc = write(fd, iov[i].iov_base, iov[i].iov_len);
    if (rc < 0)
      return done > 0 ? (ssize_t)done : -1;
    done += (size_t)rc;
    if ((size_t)rc < iov[i].iov_len)
      break;
  }
  return (ssize_t)done;
}

ssize_t preadv(int fd, const struct iovec *iov, int iovcnt,
               off_t offset) {
  if (!iov_ok(iov, iovcnt))
    return -1;
  if (offset < 0) {
    errno = EINVAL;
    return -1;
  }
  size_t done = 0;
  for (int i = 0; i < iovcnt; ++i) {
    if (iov[i].iov_len == 0)
      continue;
    ssize_t rc =
        pread(fd, iov[i].iov_base, iov[i].iov_len, offset + (off_t)done);
    if (rc < 0)
      return done > 0 ? (ssize_t)done : -1;
    done += (size_t)rc;
    if ((size_t)rc < iov[i].iov_len)
      break;
  }
  return (ssize_t)done;
}

ssize_t pwritev(int fd, const struct iovec *iov, int iovcnt,
                off_t offset) {
  if (!iov_ok(iov, iovcnt))
    return -1;
  if (offset < 0) {
    errno = EINVAL;
    return -1;
  }
  size_t done = 0;
  for (int i = 0; i < iovcnt; ++i) {
    if (iov[i].iov_len == 0)
      continue;
    ssize_t rc =
        pwrite(fd, iov[i].iov_base, iov[i].iov_len, offset + (off_t)done);
    if (rc < 0)
      return done > 0 ? (ssize_t)done : -1;
    done += (size_t)rc;
    if ((size_t)rc < iov[i].iov_len)
      break;
  }
  return (ssize_t)done;
}

int close(int fd) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FD_FREE) {
    errno = EBADF;
    return -1;
  }
  return release_slot(fd);
}

/* Duplicate `oldfd` onto the lowest free slot at or above `minfd`
 * (or exactly `exactfd` when >= 0).  The slots share the underlying
 * file/socket and its offset/state through the refcount. */
static int dup_common(int oldfd, int minfd, int exactfd) {
  if (oldfd < 0 || oldfd >= MAX_FDS || fd_table[oldfd].kind == FD_FREE) {
    errno = EBADF;
    return -1;
  }
  if (exactfd >= 0) {
    if (exactfd >= MAX_FDS) {
      errno = EBADF;
      return -1;
    }
    if (exactfd == oldfd)
      return exactfd;
  }
  int newfd = exactfd;
  if (newfd < 0) {
    for (int i = minfd < 0 ? 0 : minfd; i < MAX_FDS; ++i)
      if (fd_table[i].kind == FD_FREE) {
        newfd = i;
        break;
      }
    if (newfd < 0) {
      errno = EMFILE;
      return -1;
    }
  }
  if (fd_table[oldfd].refcount == NULL) {
    int *rc = (int *)malloc(sizeof(int));
    if (rc == NULL) {
      errno = ENOMEM;
      return -1;
    }
    *rc = 1;
    fd_table[oldfd].refcount = rc;
  }
  if (fd_table[newfd].kind != FD_FREE)
    release_slot(newfd);
  fd_table[newfd] = fd_table[oldfd];
  ++(*fd_table[newfd].refcount);
  return newfd;
}

int dup(int oldfd) { return dup_common(oldfd, 0, -1); }

int dup2(int oldfd, int newfd) {
  if (newfd < 0) {
    errno = EBADF;
    return -1;
  }
  return dup_common(oldfd, 0, newfd);
}

int fcntl(int fd, int cmd, ...) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FD_FREE) {
    errno = EBADF;
    return -1;
  }
  va_list ap;
  va_start(ap, cmd);
  void *argp = va_arg(ap, void *);
  va_end(ap);
  int arg = (int)(intptr_t)argp;
  switch (cmd) {
  case F_DUPFD:
    return dup_common(fd, arg, -1);
  case F_DUPFD_CLOEXEC:
    return dup_common(fd, arg, -1); /* CLOEXEC is a no-op: no exec */
  case F_GETFD:
    return 0;
  case F_SETFD:
    return 0; /* FD_CLOEXEC accepted, no observable effect */
  case F_GETFL:
    return fd_table[fd].flags;
  case F_SETFL: {
    int nonblock = (arg & O_NONBLOCK) != 0;
    if (fd_table[fd].kind == FD_SOCKET &&
        __wince_socket_set_nonblock != NULL) {
      if (__wince_socket_set_nonblock(fd_table[fd].sock, nonblock) != 0)
        return -1;
    }
    fd_table[fd].append = (arg & O_APPEND) != 0;
    if (fd_table[fd].append)
      fd_table[fd].flags |= O_APPEND;
    else
      fd_table[fd].flags &= ~O_APPEND;
    return __wince_fd_set_nonblock(fd, nonblock);
  }
  case F_GETLK: {
    struct flock *fl = (struct flock *)argp;
    if (fl == NULL) {
      errno = EINVAL;
      return -1;
    }
    /* No other process's locks are visible (process-local table,
     * POSIX self-semantics): nothing can block this lock. */
    fl->l_type = F_UNLCK;
    return 0;
  }
  case F_SETLK:
  case F_SETLKW: {
    struct flock *fl = (struct flock *)argp;
    if (fl == NULL || fd_table[fd].path == NULL ||
        (fl->l_type != F_RDLCK && fl->l_type != F_WRLCK &&
         fl->l_type != F_UNLCK)) {
      errno = EINVAL;
      return -1;
    }
    if (fl->l_type == F_UNLCK) {
      /* Simplified range handling: an unlock drops this process's
       * record locks overlapping the range (len 0 = to EOF). */
      off_t ustart = fl->l_start;
      off_t uend = fl->l_len == 0 ? -1 : ustart + fl->l_len;
      for (int i = 0; i < MAX_LOCKS; ++i) {
        struct rec_lock *r = &rec_locks[i];
        if (r->path == NULL || strcmp(r->path, fd_table[fd].path) != 0)
          continue;
        off_t rend = r->len == 0 ? -1 : r->start + r->len;
        int overlaps = (uend < 0 || r->start < uend) &&
                       (rend < 0 || ustart < rend);
        if (overlaps) {
          free(r->path);
          r->path = NULL;
        }
      }
      return 0;
    }
    for (int i = 0; i < MAX_LOCKS; ++i) {
      if (rec_locks[i].path != NULL)
        continue;
      rec_locks[i].path = strdup(fd_table[fd].path);
      if (rec_locks[i].path == NULL) {
        errno = ENOMEM;
        return -1;
      }
      rec_locks[i].type = fl->l_type;
      rec_locks[i].start = fl->l_start;
      rec_locks[i].len = fl->l_len;
      return 0;
    }
    errno = ENOLCK;
    return -1;
  }
  default:
    errno = EINVAL;
    return -1;
  }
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
  int32_t high = (int32_t)(offset >> 32);
  DWORD low = SetFilePointer(fd_table[fd].handle, (int32_t)offset, &high,
                             method);
  if (low == WINCE_INVALID_SET_FILE_POINTER && GetLastError() != 0)
    return __wince_set_errno_from_last_error();
  return (off_t)(((int64_t)(uint32_t)high << 32) | (uint32_t)low);
}

int unlink(const char *path) {
  char *resolved = __wince_resolve_path(path);
  if (resolved == NULL)
    return -1;
  int rc = __wince_unlink_resolved(resolved);
  int saved = errno;
  free(resolved);
  errno = saved;
  return rc;
}

int access(const char *path, int mode) {
  char *resolved = __wince_resolve_path(path);
  if (resolved == NULL)
    return -1;
  if (strcmp(resolved, "/") == 0) {
    free(resolved);
    return 0;
  }
  uint16_t *wide = __wince_resolved_to_utf16(resolved);
  free(resolved);
  if (wide == NULL)
    return -1;
  DWORD attrs = GetFileAttributesW(wide);
  free(wide);
  if (attrs == WINCE_INVALID_FILE_ATTRIBUTES)
    return __wince_set_errno_from_last_error();
  if ((mode & W_OK) && (attrs & WINCE_FILE_ATTRIBUTE_READONLY) &&
      !(attrs & WINCE_FILE_ATTRIBUTE_DIRECTORY)) {
    errno = EACCES;
    return -1;
  }
  return 0;
}

char *getcwd(char *buf, size_t size) {
  const char *cwd = cwd_utf8 != NULL ? cwd_utf8 : "/";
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

int __wince_validate_components(const char *path_utf8) {
  if (path_utf8 == NULL || path_utf8[0] == '\0') {
    errno = ENOENT;
    return -1;
  }
  /* Walk components as written, maintaining the resolved prefix.
   * "." is skipped, ".." pops (and is always valid), anything else
   * must exist; non-final components must be directories. */
  char *prefix = (path_utf8[0] == '/' || path_utf8[0] == '\\')
                     ? strdup("/")
                     : strdup(cwd_utf8 != NULL ? cwd_utf8 : "/");
  if (prefix == NULL) {
    errno = ENOMEM;
    return -1;
  }
  char work[MAX_PATH_UTF8];
  if (strlen(path_utf8) + 1 > sizeof(work)) {
    free(prefix);
    errno = ENAMETOOLONG;
    return -1;
  }
  strcpy(work, path_utf8);
  for (size_t i = 0; work[i] != '\0'; ++i)
    if (work[i] == '\\')
      work[i] = '/';
  char *save = NULL;
  /* strtok_r is not in libc-min; split manually. */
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
    int last = 1;
    if (*p == '/') {
      *p++ = '\0';
      const char *rest = p;
      while (*rest == '/')
        ++rest;
      last = *rest == '\0';
    }
    (void)save;
    if (strcmp(comp, ".") == 0)
      continue;
    if (strcmp(comp, "..") == 0) {
      char *slash = strrchr(prefix, '/');
      if (slash != NULL && slash != prefix)
        *slash = '\0';
      else
        strcpy(prefix, "/");
      continue;
    }
    char joined[MAX_PATH_UTF8];
    size_t plen = strlen(prefix), clen = strlen(comp);
    if (plen + 1 + clen + 1 > sizeof(joined)) {
      errno = ENAMETOOLONG;
      rc = -1;
      break;
    }
    memcpy(joined, prefix, plen);
    joined[plen] = '/';
    memcpy(joined + plen + 1, comp, clen + 1);
    char *normal = normalise_absolute(joined);
    if (normal == NULL) {
      rc = -1;
      break;
    }
    uint16_t *wide = __wince_resolved_to_utf16(normal);
    if (wide == NULL) {
      free(normal);
      rc = -1;
      break;
    }
    DWORD attrs = GetFileAttributesW(wide);
    free(wide);
    if (attrs == WINCE_INVALID_FILE_ATTRIBUTES &&
        strcmp(normal, "/") != 0) {
      free(normal);
      rc = __wince_set_errno_from_last_error();
      break;
    }
    if (!last && strcmp(normal, "/") != 0 &&
        !(attrs & WINCE_FILE_ATTRIBUTE_DIRECTORY)) {
      free(normal);
      errno = ENOTDIR;
      rc = -1;
      break;
    }
    free(prefix);
    prefix = normal;
  }
  free(prefix);
  return rc;
}

int chdir(const char *path) {
  if (__wince_validate_components(path) != 0)
    return -1;
  char *resolved = __wince_resolve_path(path);
  if (resolved == NULL)
    return -1;
  if (strcmp(resolved, "/") != 0) {
    uint16_t *wide = __wince_resolved_to_utf16(resolved);
    if (wide == NULL) {
      free(resolved);
      return -1;
    }
    DWORD attrs = GetFileAttributesW(wide);
    free(wide);
    if (attrs == WINCE_INVALID_FILE_ATTRIBUTES) {
      free(resolved);
      return __wince_set_errno_from_last_error();
    }
    if ((attrs & WINCE_FILE_ATTRIBUTE_DIRECTORY) == 0) {
      free(resolved);
      errno = ENOTDIR;
      return -1;
    }
  }
  free(cwd_utf8);
  cwd_utf8 = resolved;
  return 0;
}

int isatty(int fd) {
  (void)fd;
  return 0;
}

/* --- io.h: MSVC-compat underscore names over the fd layer --- */

#include <io.h>

int _open(const char *path, int flags, ...) {
  va_list ap;
  va_start(ap, flags);
  int mode = (flags & O_CREAT) ? va_arg(ap, int) : 0666;
  va_end(ap);
  return open(path, flags, mode);
}

int _wopen(const wchar_t *path, int flags, ...) {
  va_list ap;
  va_start(ap, flags);
  int mode = (flags & O_CREAT) ? va_arg(ap, int) : 0666;
  va_end(ap);
  if (path == NULL) {
    errno = EINVAL;
    return -1;
  }
  size_t cap = __wince_utf16_to_utf8_len((const uint16_t *)path) + 1;
  char *utf8 = (char *)malloc(cap);
  if (utf8 == NULL) {
    errno = ENOMEM;
    return -1;
  }
  __wince_utf16_to_utf8(utf8, cap, (const uint16_t *)path);
  /* Wide paths from Windows-style code use '\\' separators; the fd
   * layer resolves '/' (and treats '\\' as a name character). */
  for (char *p = utf8; *p; p++)
    if (*p == '\\')
      *p = '/';
  int fd = open(utf8, flags, mode);
  free(utf8);
  return fd;
}

int _close(int fd) { return close(fd); }
int _read(int fd, void *buf, unsigned int count) {
  ssize_t n = read(fd, buf, count);
  return n < 0 ? -1 : (int)n;
}
int _write(int fd, const void *buf, unsigned int count) {
  ssize_t n = write(fd, buf, count);
  return n < 0 ? -1 : (int)n;
}
long _lseek(int fd, long offset, int whence) {
  off_t r = lseek(fd, offset, whence);
  return r < 0 ? -1L : (long)r;
}
long long _lseeki64(int fd, long long offset, int whence) {
  off_t r = lseek(fd, (off_t)offset, whence);
  return r < 0 ? -1LL : (long long)r;
}
int _access(const char *path, int mode) { return access(path, mode); }
int _isatty(int fd) { return isatty(fd); }
int _unlink(const char *path) { return unlink(path); }
int _setmode(int fd, int mode) {
  (void)mode; /* everything is binary; _O_TEXT is accepted, ignored */
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FD_FREE) {
    errno = EBADF;
    return -1;
  }
  return O_BINARY;
}

/* --- sys/file.h: BSD flock over the process-local table --- */

#include <sys/file.h>

int flock(int fd, int operation) {
  if (fd < 0 || fd >= MAX_FDS || fd_table[fd].kind == FD_FREE) {
    errno = EBADF;
    return -1;
  }
  int type = operation & (LOCK_SH | LOCK_EX | LOCK_UN);
  if (type != LOCK_SH && type != LOCK_EX && type != LOCK_UN) {
    errno = EINVAL;
    return -1;
  }
  /* Stable description identity: the shared refcount block. */
  if (fd_table[fd].refcount == NULL) {
    int *rc = (int *)malloc(sizeof(int));
    if (rc == NULL) {
      errno = ENOMEM;
      return -1;
    }
    *rc = 1;
    fd_table[fd].refcount = rc;
  }
  void *desc = fd_table[fd].refcount;
  const char *path = fd_table[fd].path != NULL ? fd_table[fd].path : "";
  if (type == LOCK_UN) {
    drop_flocks(desc);
    return 0;
  }
  for (;;) {
    int conflict = 0;
    for (int i = 0; i < MAX_LOCKS; ++i) {
      struct flock_entry *e = &flock_table[i];
      if (e->desc == NULL || e->desc == desc || strcmp(e->path, path) != 0)
        continue;
      if (type == LOCK_EX || e->type == LOCK_EX)
        conflict = 1;
    }
    if (!conflict)
      break;
    if (operation & LOCK_NB) {
      errno = EWOULDBLOCK;
      return -1;
    }
    Sleep(10); /* blocking flock: poll (fd layer has no wait queue) */
  }
  for (int i = 0; i < MAX_LOCKS; ++i) {
    struct flock_entry *e = &flock_table[i];
    if (e->desc == desc) { /* convert existing lock */
      e->type = type;
      return 0;
    }
  }
  for (int i = 0; i < MAX_LOCKS; ++i) {
    struct flock_entry *e = &flock_table[i];
    if (e->desc != NULL)
      continue;
    e->path = strdup(path);
    if (e->path == NULL) {
      errno = ENOMEM;
      return -1;
    }
    e->desc = desc;
    e->type = type;
    return 0;
  }
  errno = ENOLCK;
  return -1;
}

/* --- io.h MSVC CRT additions (design/msvc.md) --- */

#include <sys/stat.h>

long long _filelengthi64(int fd) {
  struct stat st;
  if (fstat(fd, &st) != 0)
    return -1;
  return st.st_size;
}

long _filelength(int fd) {
  long long n = _filelengthi64(fd);
  return n < 0 ? -1L : (long)n;
}

long long _telli64(int fd) {
  off_t r = lseek(fd, 0, SEEK_CUR);
  return r < 0 ? -1LL : (long long)r;
}

long _tell(int fd) {
  long long r = _telli64(fd);
  return r < 0 ? -1L : (long)r;
}

int _eof(int fd) {
  long long pos = _telli64(fd);
  long long len = _filelengthi64(fd);
  if (pos < 0 || len < 0)
    return -1;
  return pos >= len ? 1 : 0;
}

int _chsize(int fd, long size) { return ftruncate(fd, size); }

int _dup(int fd) { return dup(fd); }
int _dup2(int oldfd, int newfd) { return dup2(oldfd, newfd); }

/* _pipe lives in socket.c next to pipe(): defining it here would
 * pull socket.o (and ws2 imports) into every program that links
 * file.o, including hello. */
