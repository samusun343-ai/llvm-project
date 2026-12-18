//===-- WinCE sysroot base contracts (complete layer) -----------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// See complete.h for the contract list.  Classification, in the
// project's terms: virtual identity and the virtual console are
// (2) similar-but-different, corrected in the compatibility layer
// (there is no native user or console to expose); the SCM_RIGHTS
// broker is (4) no counterpart, alternative provided (descriptor
// descriptions + transfer file + named event instead of kernel
// fd passing, which CE does not have); sink kinds / set_std_fd /
// set_file_attributes are (3) specification separation (native
// state the POSIX surface cannot express).
//
// Nothing here imports ws2 at link time: the broker resolves it
// at runtime like process.cpp's pipe proxy, so programs that use
// none of this pull neither this object nor a ws2 import through
// it.  (The spawn/identity paths do reference it directly; that
// is the price of one identity state, and it is small.)
//
//===----------------------------------------------------------------------===//

#include "src/__support/OSUtil/wince/complete.h"

#include "src/__support/OSUtil/wince/contracts.h"

#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/errno.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/OSUtil/wince/process.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/string/memory_utils/inline_memcpy.h"

#include <stddef.h>
#include <stdint.h>

// Socket-layer hook (socket.cpp): mark a broker-materialised
// socket as AF_UNIX/connected so ancillary data can be sent on
// it in turn.  Weak: absent when the socket layer is not linked,
// in which case no socket fd can exist to materialise anyway.
extern "C" __attribute__((weak)) void __wince_socket_mark_unix(int fd);

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace complete {
namespace {

size_t str_len(const char *s) {
  size_t n = 0;
  while (s[n] != '\0')
    ++n;
  return n;
}
[[maybe_unused]] bool str_eq(const char *a, const char *b) {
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
[[maybe_unused]] void mem_zero(void *dst, size_t n) {
  auto *p = static_cast<unsigned char *>(dst);
  for (size_t i = 0; i < n; ++i)
    p[i] = 0;
}

// Lazily initialised critical section, the pattern used by the
// heap/fd/process layers.
struct LazyLock {
  CRITICAL_SECTION cs;
  volatile int32_t state; // 0=uninit 1=initing 2=ready
  void lock() {
    if (state != 2) {
      if (::InterlockedCompareExchange(&state, 1, 0) == 0) {
        ::InitializeCriticalSection(&cs);
        ::InterlockedExchange(&state, 2);
      } else {
        while (state != 2)
          ::Sleep(0);
      }
    }
    ::EnterCriticalSection(&cs);
  }
  void unlock() { ::LeaveCriticalSection(&cs); }
};

} // namespace

// --- virtual identity -----------------------------------------------------

namespace {
struct Identity {
  int32_t ruid, euid, suid;
  int32_t rgid, egid, sgid;
  int32_t groups[32];
  int group_count;
};
// The single virtual user starts in its own group 0, so
// getgroups/__wince_current_identity report [0] -- the same set
// stat reports as gid -- until setgroups replaces it (including
// with the empty set, which then really is empty).
Identity identity = {0, 0, 0, 0, 0, 0, {0}, 1};
LazyLock identity_lock;

bool valid_id(int32_t id) { return id >= 0; }
} // namespace

int32_t identity_ruid() { return identity.ruid; }
int32_t identity_euid() { return identity.euid; }
int32_t identity_suid() { return identity.suid; }
int32_t identity_rgid() { return identity.rgid; }
int32_t identity_egid() { return identity.egid; }
int32_t identity_sgid() { return identity.sgid; }

int identity_setuid(int32_t uid) {
  if (!valid_id(uid))
    return EINVAL;
  identity_lock.lock();
  int rc = 0;
  if (identity.euid == 0) {
    identity.ruid = identity.euid = identity.suid = uid;
  } else if (uid == identity.ruid || uid == identity.suid) {
    identity.euid = uid;
  } else {
    rc = EPERM;
  }
  identity_lock.unlock();
  return rc;
}
int identity_setgid(int32_t gid) {
  if (!valid_id(gid))
    return EINVAL;
  identity_lock.lock();
  int rc = 0;
  if (identity.euid == 0) {
    identity.rgid = identity.egid = identity.sgid = gid;
  } else if (gid == identity.rgid || gid == identity.sgid) {
    identity.egid = gid;
  } else {
    rc = EPERM;
  }
  identity_lock.unlock();
  return rc;
}
int identity_seteuid(int32_t uid) {
  if (!valid_id(uid))
    return EINVAL;
  identity_lock.lock();
  int rc = 0;
  if (identity.euid == 0 || uid == identity.ruid || uid == identity.euid ||
      uid == identity.suid)
    identity.euid = uid;
  else
    rc = EPERM;
  identity_lock.unlock();
  return rc;
}
int identity_setegid(int32_t gid) {
  if (!valid_id(gid))
    return EINVAL;
  identity_lock.lock();
  int rc = 0;
  if (identity.euid == 0 || gid == identity.rgid || gid == identity.egid ||
      gid == identity.sgid)
    identity.egid = gid;
  else
    rc = EPERM;
  identity_lock.unlock();
  return rc;
}
int identity_setreuid(int32_t ruid, int32_t euid) {
  if ((ruid != -1 && !valid_id(ruid)) || (euid != -1 && !valid_id(euid)))
    return EINVAL;
  identity_lock.lock();
  int rc = 0;
  if (identity.euid != 0) {
    // Unprivileged: ruid may only become the old euid, euid only
    // one of r/e/s (POSIX).  Checked before anything changes.
    if (ruid != -1 && ruid != identity.ruid && ruid != identity.euid)
      rc = EPERM;
    if (euid != -1 && euid != identity.ruid && euid != identity.euid &&
        euid != identity.suid)
      rc = EPERM;
  }
  if (rc == 0) {
    if (ruid != -1)
      identity.ruid = ruid;
    if (euid != -1)
      identity.euid = euid;
    // Saved id follows when ruid was set, or euid was set to a
    // value other than the old ruid (POSIX setreuid rule).
    if (ruid != -1 || (euid != -1 && euid != identity.ruid))
      identity.suid = identity.euid;
  }
  identity_lock.unlock();
  return rc;
}
int identity_setregid(int32_t rgid, int32_t egid) {
  if ((rgid != -1 && !valid_id(rgid)) || (egid != -1 && !valid_id(egid)))
    return EINVAL;
  identity_lock.lock();
  int rc = 0;
  if (identity.euid != 0) {
    if (rgid != -1 && rgid != identity.rgid && rgid != identity.egid)
      rc = EPERM;
    if (egid != -1 && egid != identity.rgid && egid != identity.egid &&
        egid != identity.sgid)
      rc = EPERM;
  }
  if (rc == 0) {
    if (rgid != -1)
      identity.rgid = rgid;
    if (egid != -1)
      identity.egid = egid;
    if (rgid != -1 || (egid != -1 && egid != identity.rgid))
      identity.sgid = identity.egid;
  }
  identity_lock.unlock();
  return rc;
}
int identity_setresuid(int32_t ruid, int32_t euid, int32_t suid) {
  const int32_t want[3] = {ruid, euid, suid};
  for (int32_t v : want)
    if (v != -1 && !valid_id(v))
      return EINVAL;
  identity_lock.lock();
  int rc = 0;
  if (identity.euid != 0) {
    for (int32_t v : want)
      if (v != -1 && v != identity.ruid && v != identity.euid &&
          v != identity.suid)
        rc = EPERM;
  }
  if (rc == 0) {
    if (ruid != -1)
      identity.ruid = ruid;
    if (euid != -1)
      identity.euid = euid;
    if (suid != -1)
      identity.suid = suid;
  }
  identity_lock.unlock();
  return rc;
}
int identity_setresgid(int32_t rgid, int32_t egid, int32_t sgid) {
  const int32_t want[3] = {rgid, egid, sgid};
  for (int32_t v : want)
    if (v != -1 && !valid_id(v))
      return EINVAL;
  identity_lock.lock();
  int rc = 0;
  if (identity.euid != 0) {
    for (int32_t v : want)
      if (v != -1 && v != identity.rgid && v != identity.egid &&
          v != identity.sgid)
        rc = EPERM;
  }
  if (rc == 0) {
    if (rgid != -1)
      identity.rgid = rgid;
    if (egid != -1)
      identity.egid = egid;
    if (sgid != -1)
      identity.sgid = sgid;
  }
  identity_lock.unlock();
  return rc;
}
int identity_getgroups(int size, int32_t *list) {
  if (size < 0)
    return -EINVAL;
  identity_lock.lock();
  int count = identity.group_count;
  if (size == 0) {
    identity_lock.unlock();
    return count;
  }
  if (list == nullptr) {
    identity_lock.unlock();
    return -EFAULT;
  }
  if (size < count) {
    identity_lock.unlock();
    return -EINVAL;
  }
  for (int i = 0; i < count; ++i)
    list[i] = identity.groups[i];
  identity_lock.unlock();
  return count;
}
int identity_setgroups(size_t size, const int32_t *list) {
  if (size > 32)
    return EINVAL;
  if (size > 0 && list == nullptr)
    return EFAULT;
  for (size_t i = 0; i < size; ++i)
    if (!valid_id(list[i]))
      return EINVAL;
  identity_lock.lock();
  int rc = 0;
  if (identity.euid != 0) {
    rc = EPERM; // supplementary groups are privileged state
  } else {
    for (size_t i = 0; i < size; ++i)
      identity.groups[i] = list[i];
    identity.group_count = static_cast<int>(size);
  }
  identity_lock.unlock();
  return rc;
}
int identity_initgroups(const char *user, int32_t group) {
  (void)user; // one virtual user database: the group is the list
  if (!valid_id(group))
    return EINVAL;
  return identity_setgroups(1, &group);
}
void identity_install(int32_t ruid, int32_t euid, int32_t rgid, int32_t egid,
                      const int32_t *groups, size_t group_count) {
  identity_lock.lock();
  identity.ruid = ruid;
  identity.euid = euid;
  identity.suid = euid;
  identity.rgid = rgid;
  identity.egid = egid;
  identity.sgid = egid;
  if (group_count > 32)
    group_count = 32;
  for (size_t i = 0; i < group_count; ++i)
    identity.groups[i] = groups[i];
  identity.group_count = static_cast<int>(group_count);
  identity_lock.unlock();
}

IdentitySnapshot identity_snapshot() {
  identity_lock.lock();
  IdentitySnapshot out{};
  out.ruid = identity.ruid;
  out.euid = identity.euid;
  out.suid = identity.suid;
  out.rgid = identity.rgid;
  out.egid = identity.egid;
  out.sgid = identity.sgid;
  out.ngroups = static_cast<uint32_t>(identity.group_count);
  for (int i = 0; i < identity.group_count; ++i)
    out.groups[i] = identity.groups[i];
  identity_lock.unlock();
  return out;
}
void identity_install_full(const IdentitySnapshot &id) {
  identity_lock.lock();
  identity.ruid = id.ruid;
  identity.euid = id.euid;
  identity.suid = id.suid;
  identity.rgid = id.rgid;
  identity.egid = id.egid;
  identity.sgid = id.sgid;
  uint32_t count = id.ngroups > 32 ? 32 : id.ngroups;
  for (uint32_t i = 0; i < count; ++i)
    identity.groups[i] = id.groups[i];
  identity.group_count = static_cast<int>(count);
  identity_lock.unlock();
}


// --- sink kinds / set_std_fd / set_file_attributes ------------------------
//
// Return convention for this family: 0 on success, -1 with errno
// set on failure (the __wince_open convention), except the kind
// queries, which return the kind or -1 with errno set.

namespace {

int sink_kind_of(int fd) {
  if (fd < 0 || fd >= MAX_FDS)
    return -1;
  switch (fd_kind(fd)) {
  case FdKind::FREE:
  case FdKind::RESERVED:
    return WINCE_SINK_CLOSED;
  case FdKind::NULL_IN:
    return WINCE_SINK_NULL_IN;
  case FdKind::DEBUG_OUT:
    return WINCE_SINK_DEBUG_OUT;
  case FdKind::FILE:
    return WINCE_SINK_FILE;
  case FdKind::DIR:
    return WINCE_SINK_DIRECTORY;
  case FdKind::SOCKET:
    return WINCE_SINK_SOCKET;
  case FdKind::PIPE_FILE:
    return WINCE_SINK_PIPE;
  case FdKind::VIRTUAL_CONSOLE:
    return WINCE_SINK_CONSOLE;
  case FdKind::EXT:
    return WINCE_SINK_EXT;
  case FdKind::NULL_DEV: {
    const char *path = fd_path(fd);
    if (path != nullptr) {
      if (is_special_path(path, "/dev/null"))
        return WINCE_SINK_DEV_NULL;
      if (is_special_path(path, "/dev/zero"))
        return WINCE_SINK_DEV_ZERO;
      if (is_special_path(path, "/dev/full"))
        return WINCE_SINK_DEV_FULL;
      if (is_special_path(path, "/dev/urandom") ||
          is_special_path(path, "/dev/random"))
        return WINCE_SINK_DEV_URANDOM;
      if (is_special_path(path, "/dev/tty"))
        return WINCE_SINK_DEV_TTY;
    }
    return WINCE_SINK_OTHER;
  }
  }
  return WINCE_SINK_UNKNOWN;
}

int fail_errno(int error) {
  libc_errno = error;
  return -1;
}

} // namespace

extern "C" int __wince_fd_sink_kind(int fd) {
  int kind = sink_kind_of(fd);
  if (kind < 0)
    return fail_errno(EBADF);
  return kind;
}

// Sink kind of a standard fd (0, 1 or 2).  This is how std tells
// "stdout is the debug sink" from "stdout is a file / pipe /
// console" without guessing from isatty-style probes.
extern "C" int __wince_std_fd_sink_kind(int std_fd) {
  if (std_fd < 0 || std_fd > 2)
    return fail_errno(EINVAL);
  return __wince_fd_sink_kind(std_fd);
}

// Replace a standard fd with a duplicate of `source_fd` (the
// source stays open; the two share the open file description,
// exactly like dup2(source, std_fd)).  source_fd == -1 closes
// the standard fd.  On failure the standard fd is untouched.
extern "C" int __wince_set_std_fd(int std_fd, int source_fd) {
  if (std_fd < 0 || std_fd > 2)
    return fail_errno(EINVAL);
  if (source_fd == -1) {
    int rc = fd_close(std_fd);
    return rc == 0 ? 0 : fail_errno(rc);
  }
  if (!fd_is_open(source_fd))
    return fail_errno(EBADF);
  if (source_fd == std_fd)
    return 0;
  auto duped = fd_dup(source_fd, 0, std_fd);
  if (!duped.has_value())
    return fail_errno(duped.error());
  return 0;
}

// Replace a standard fd with a fresh sink of the given kind.
// Accepted kinds: NULL_IN, DEBUG_OUT, CONSOLE (the shared default
// virtual console), DEV_NULL, DEV_ZERO, DEV_FULL, DEV_TTY, and
// FILE with `path` (opened read for fd 0, write/truncate for
// fd 1/2; use __wince_set_std_fd with an already-open fd for any
// other disposition).  path is ignored for the other kinds.
extern "C" int __wince_set_std_sink(int std_fd, int kind, const char *path);

extern "C" int __wince_console_open(int which); // below

extern "C" int __wince_set_std_sink(int std_fd, int kind, const char *path) {
  if (std_fd < 0 || std_fd > 2)
    return fail_errno(EINVAL);
  int scratch = -1;
  switch (kind) {
  case WINCE_SINK_NULL_IN: {
    auto opened = fd_open_flags(AT_FDCWD_VALUE, "/dev/null", O_RDONLY_V);
    if (!opened.has_value())
      return fail_errno(opened.error());
    scratch = opened.value();
    break;
  }
  case WINCE_SINK_DEBUG_OUT: {
    auto opened = fd_open_debug();
    if (!opened.has_value())
      return fail_errno(opened.error());
    scratch = opened.value();
    break;
  }
  case WINCE_SINK_CONSOLE:
    scratch = __wince_console_open(0);
    if (scratch < 0)
      return -1; // errno already set
    break;
  case WINCE_SINK_DEV_NULL:
  case WINCE_SINK_DEV_ZERO:
  case WINCE_SINK_DEV_FULL:
  case WINCE_SINK_DEV_TTY: {
    const char *dev = kind == WINCE_SINK_DEV_NULL  ? "/dev/null"
                      : kind == WINCE_SINK_DEV_ZERO ? "/dev/zero"
                      : kind == WINCE_SINK_DEV_FULL ? "/dev/full"
                                                    : "/dev/tty";
    auto opened = fd_open_flags(AT_FDCWD_VALUE, dev, O_RDWR_V);
    if (!opened.has_value())
      return fail_errno(opened.error());
    scratch = opened.value();
    break;
  }
  case WINCE_SINK_FILE: {
    if (path == nullptr || path[0] == '\0')
      return fail_errno(EINVAL);
    int rc = stdio_set_file(std_fd, path, std_fd == 0 ? 0 : 1);
    return rc == 0 ? 0 : fail_errno(rc);
  }
  default:
    return fail_errno(EINVAL);
  }
  int rc = __wince_set_std_fd(std_fd, scratch);
  fd_close(scratch);
  return rc;
}

// Native file attributes (FILE_ATTRIBUTE_*), by fd (fd >= 0,
// path ignored) or by path (fd < 0).  Only the bits the CE
// filesystem represents are accepted -- READONLY/HIDDEN/SYSTEM/
// ARCHIVE/NORMAL, plus DIRECTORY when it already matches the
// target -- anything else is EINVAL rather than silently dropped,
// the __wince_open rule.  NORMAL stands alone: combined with
// other bits it is cleared, as CreateFileW treats it.
extern "C" int __wince_set_file_attributes_ex(int fd, const char *path,
                                              uint32_t attributes) {
  constexpr uint32_t KNOWN = 0x00000001u /* READONLY */ |
                             0x00000002u /* HIDDEN */ |
                             0x00000004u /* SYSTEM */ |
                             0x00000010u /* DIRECTORY */ |
                             0x00000020u /* ARCHIVE */ |
                             0x00000080u /* NORMAL */;
  if ((attributes & ~KNOWN) != 0)
    return fail_errno(EINVAL);
  const char *resolved = nullptr;
  char *owned = nullptr;
  if (fd >= 0) {
    if (!fd_is_open(fd))
      return fail_errno(EBADF);
    resolved = fd_path(fd);
    if (resolved == nullptr)
      return fail_errno(EINVAL); // socket/console/debug: no file
  } else {
    if (path == nullptr)
      return fail_errno(EFAULT);
    int error = 0;
    owned = resolve_path(path, &error);
    if (owned == nullptr)
      return fail_errno(error);
    resolved = owned;
  }
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  heap_free(owned);
  if (wide == nullptr)
    return fail_errno(error);
  DWORD current = ::GetFileAttributesW(wide);
  if (current == INVALID_FILE_ATTRIBUTES) {
    int rc = last_errno();
    heap_free(wide);
    return fail_errno(rc);
  }
  bool is_dir = (current & FILE_ATTRIBUTE_DIRECTORY) != 0;
  if (((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != is_dir) {
    heap_free(wide);
    return fail_errno(EINVAL); // the directory bit is not settable
  }
  uint32_t attrs = attributes & ~FILE_ATTRIBUTE_DIRECTORY;
  if ((attrs & 0x80u) != 0 && (attrs & ~0x80u) != 0)
    attrs &= ~0x80u;
  if (attrs == 0)
    attrs = 0x80u; // NORMAL: "no other attributes"
  BOOL ok = ::SetFileAttributesW(wide, attrs);
  int rc = ok ? 0 : last_errno();
  heap_free(wide);
  return ok ? 0 : fail_errno(rc);
}

// Current native attributes, same addressing as above; returns
// the FILE_ATTRIBUTE_* mask or 0xFFFFFFFF with errno set.
extern "C" uint32_t __wince_get_file_attributes(int fd, const char *path) {
  const char *resolved = nullptr;
  char *owned = nullptr;
  if (fd >= 0) {
    if (!fd_is_open(fd)) {
      libc_errno = EBADF;
      return 0xFFFFFFFFu;
    }
    resolved = fd_path(fd);
    if (resolved == nullptr) {
      libc_errno = EINVAL;
      return 0xFFFFFFFFu;
    }
  } else {
    if (path == nullptr) {
      libc_errno = EFAULT;
      return 0xFFFFFFFFu;
    }
    int error = 0;
    owned = resolve_path(path, &error);
    if (owned == nullptr) {
      libc_errno = error;
      return 0xFFFFFFFFu;
    }
    resolved = owned;
  }
  int error = 0;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  heap_free(owned);
  if (wide == nullptr) {
    libc_errno = error;
    return 0xFFFFFFFFu;
  }
  DWORD attrs = ::GetFileAttributesW(wide);
  if (attrs == INVALID_FILE_ATTRIBUTES)
    libc_errno = last_errno();
  heap_free(wide);
  return attrs;
}

// --- std::os::wince contract shapes over the above -------------------------
// (contracts.h / CONTRACTS.md: rust names, OS-layer implementations.)

extern "C" int __wince_set_file_attributes(const char *path,
                                           uint32_t attributes) {
  return __wince_set_file_attributes_ex(-1, path, attributes);
}
extern "C" int __wince_fset_file_attributes(int fd, uint32_t attributes) {
  return __wince_set_file_attributes_ex(fd, nullptr, attributes);
}

extern "C" void *__wince_std_handle(int which) {
  if (which < 0 || which > 2)
    return nullptr;
  // Only a FILE-backed slot has a native handle to borrow; the
  // synthetic sinks (null/debug/console/pipe/socket/ext) report
  // nullptr, which is the contract's "synthetic" answer.
  return fd_handle(which);
}

extern "C" int __wince_set_std_handle(int which, void *handle) {
  if (which < 0 || which > 2)
    return fail_errno(EINVAL);
  if (handle == nullptr) {
    // Detach to the null device: read EOF, write discard.
    return __wince_set_std_sink(which, WINCE_SINK_DEV_NULL, nullptr);
  }
  if (handle == INVALID_HANDLE_VALUE)
    return fail_errno(EINVAL);
  // A handle the fd table already owns: dup2 its descriptor onto
  // the slot (shared description, exactly dup2 semantics).
  int owned_fd = fd_for_handle(static_cast<HANDLE>(handle));
  if (owned_fd >= 0)
    return __wince_set_std_fd(which, owned_fd);
  // Otherwise duplicate first (fd-layer reopen clone for a known
  // file handle; DuplicateHandle with the pseudo-handle is
  // measured EBADF here -- see fd.cpp duplicate_handle), adopt
  // the duplicate into a scratch fd, then dup2 it onto the slot:
  // the caller keeps the original, and on any failure the slot
  // is untouched.
  int dup_error = 0;
  HANDLE dup = duplicate_handle(static_cast<HANDLE>(handle), &dup_error);
  if (dup == nullptr)
    return fail_errno(dup_error);
  int scratch = __wince_handle_to_fd(dup);
  if (scratch < 0) {
    ::CloseHandle(dup);
    return -1; // errno set by __wince_handle_to_fd
  }
  int rc = __wince_set_std_fd(which, scratch);
  fd_close(scratch);
  return rc;
}

extern "C" int __wince_current_identity(uint32_t *uid, uint32_t *gid,
                                        uint32_t *groups,
                                        size_t capacity) {
  if (uid == nullptr || gid == nullptr ||
      (capacity > 0 && groups == nullptr))
    return fail_errno(EFAULT);
  IdentitySnapshot snap = identity_snapshot();
  // The identity std validates spawn uid/gid/groups against is
  // the effective one (what geteuid/getegid/getgroups report).
  *uid = static_cast<uint32_t>(snap.euid);
  *gid = static_cast<uint32_t>(snap.egid);
  size_t n = snap.ngroups < capacity ? snap.ngroups : capacity;
  for (size_t i = 0; i < n; ++i)
    groups[i] = static_cast<uint32_t>(snap.groups[i]);
  return static_cast<int>(snap.ngroups);
}

extern "C" int __wince_chroot(const char *dir) {
  if (dir == nullptr)
    return fail_errno(EFAULT);
  // POSIX chroot is privileged; in the virtual identity model
  // that is euid 0 (the spawn-extension chroot rule agrees).
  if (identity_euid() != 0)
    return fail_errno(EPERM);
  int rc = chroot_path(dir); // validates existence/directory, keeps
                             // the old root on failure, cwd untouched
  return rc == 0 ? 0 : fail_errno(rc);
}

extern "C" int __wince_mkfifo(const char *path, uint32_t mode) {
  (void)mode; // marker fifo: no permission bits to store (mkfifo
              // entrypoint behaves the same)
  if (path == nullptr)
    return fail_errno(EFAULT);
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved == nullptr)
    return fail_errno(error);
  int rc = fifo_create_resolved(resolved);
  heap_free(resolved);
  return rc == 0 ? 0 : fail_errno(rc);
}

extern "C" int __wince_symlink(const char *original, const char *link,
                               int is_dir) {
  if (original == nullptr || link == nullptr)
    return fail_errno(EFAULT);
  if (original[0] == '\0' || link[0] == '\0')
    return fail_errno(ENOENT);
  int error = 0;
  char *resolved = resolve_path(link, &error);
  if (resolved == nullptr)
    return fail_errno(error);
  // Target stored verbatim (relative stays relative); the
  // declared kind is recorded in the marker header.
  int rc = symlink_create_resolved_kind(original, resolved, is_dir != 0);
  heap_free(resolved);
  return rc == 0 ? 0 : fail_errno(rc);
}

// --- virtual console ------------------------------------------------------
//
// A screen buffer sink: writes are decoded from the console
// codepage, parsed for the usual ANSI/VT escapes, and laid out
// in a cols x rows cell grid with scrollback; reads return input
// fed with __wince_console_feed_input, encoded back into the
// codepage.  This is the alternative transport for "stdout is a
// console" on a device with no console subsystem: a GUI front
// end (or a test) snapshots the grid and feeds keystrokes, the
// program sees an ordinary fd.  isatty() is true for it: the
// merged contract (contracts.h) makes the virtual console the
// terminal std::os::wince::console attaches to, and isatty /
// __wince_fd_is_terminal / IsTerminal must agree.  The sink-kind
// query still tells callers exactly which sink an fd is.
//
// Codepage conversion uses the device MultiByteToWideChar /
// WideCharToMultiByte when coredll provides them (resolved at
// runtime, so no new import), which covers CP932 and friends
// with the device's own tables.  Built-in fallbacks cover UTF-8
// (65001), CP437, CP1252 and Latin-1 (28591); setting a codepage
// that neither path can convert is EINVAL at set time, not a
// silent mojibake later.

namespace {

[[maybe_unused]] constexpr int CONSOLE_MAX = 16;
[[maybe_unused]] constexpr int CONSOLE_DEFAULT_COLS = 80;
[[maybe_unused]] constexpr int CONSOLE_DEFAULT_ROWS = 30;
[[maybe_unused]] constexpr int CONSOLE_SCROLLBACK = 256;
[[maybe_unused]] constexpr int CONSOLE_INPUT_CAP = 4096;

struct Console {
  bool used;
  bool is_default;
  int refcount; // open fds
  int cols;
  int rows;
  __wince_console_cell *cells; // rows * cols
  // Scrollback ring: whole lines, oldest first from sb_start.
  __wince_console_cell *scrollback; // CONSOLE_SCROLLBACK * cols
  int sb_start;
  int sb_count;
  int cursor_x;
  int cursor_y;
  int saved_x;
  int saved_y;
  uint16_t attr; // fg 7, bg 0
  uint32_t codepage;
  // Input queue (UTF-16 units, ring).
  uint16_t input[CONSOLE_INPUT_CAP];
  int input_head;
  int input_count;
  // std::os::wince::console state (default console only in
  // practice): title and ENABLE_* mode masks.  Modes start at 0
  // (raw: no echo, no line buffering) so __wince_console_open
  // users see the historical behaviour; attach() installs the
  // desktop defaults on first attach.
  uint16_t title[128];
  uint32_t mode_in;
  uint32_t mode_out;
  bool modes_initialised;
  // Escape parser state, across writes.
  int esc_state; // 0=ground 1=ESC 2=CSI 3=OSC 4=charset
  char esc_params[32];
  int esc_param_len;
  bool esc_private;
};

Console consoles[CONSOLE_MAX];
LazyLock console_lock;

Console *console_of(uintptr_t id_plus_one) {
  if (id_plus_one == 0 || id_plus_one > CONSOLE_MAX)
    return nullptr;
  Console *con = &consoles[id_plus_one - 1];
  return con->used ? con : nullptr;
}

bool console_alloc_grid(Console *con) {
  size_t cells = static_cast<size_t>(con->cols) * con->rows;
  size_t sb = static_cast<size_t>(con->cols) * CONSOLE_SCROLLBACK;
  con->cells = static_cast<__wince_console_cell *>(
      heap_alloc(cells * sizeof(__wince_console_cell)));
  con->scrollback = static_cast<__wince_console_cell *>(
      heap_alloc(sb * sizeof(__wince_console_cell)));
  if (con->cells == nullptr || con->scrollback == nullptr) {
    heap_free(con->cells);
    heap_free(con->scrollback);
    con->cells = con->scrollback = nullptr;
    return false;
  }
  for (size_t i = 0; i < cells; ++i)
    con->cells[i] = {static_cast<uint16_t>(' '), con->attr};
  con->sb_start = 0;
  con->sb_count = 0;
  con->cursor_x = con->cursor_y = 0;
  return true;
}

// Caller holds console_lock.  Returns id+1 or 0.
uintptr_t console_create_locked(bool is_default) {
  for (int i = 0; i < CONSOLE_MAX; ++i) {
    Console *con = &consoles[i];
    if (con->used)
      continue;
    *con = Console{};
    con->cols = CONSOLE_DEFAULT_COLS;
    con->rows = CONSOLE_DEFAULT_ROWS;
    con->attr = 7;
    con->codepage = 65001;
    con->used = true;
    con->is_default = is_default;
    con->refcount = 0;
    if (!console_alloc_grid(con)) {
      con->used = false;
      return 0;
    }
    return static_cast<uintptr_t>(i + 1);
  }
  return 0;
}

uintptr_t console_default_locked() {
  for (int i = 0; i < CONSOLE_MAX; ++i)
    if (consoles[i].used && consoles[i].is_default)
      return static_cast<uintptr_t>(i + 1);
  return console_create_locked(true);
}

// --- codepage conversion --------------------------------------------------

struct CodepageApi {
  int (*mb_to_wide)(uint32_t, uint32_t, const char *, int, uint16_t *, int);
  int (*wide_to_mb)(uint32_t, uint32_t, const uint16_t *, int, char *, int,
                    const char *, int *);
  bool resolved;
  bool present;
};
CodepageApi codepage_api;
LazyLock codepage_lock;

CodepageApi *resolve_codepage_api() {
  codepage_lock.lock();
  if (!codepage_api.resolved) {
    codepage_api.resolved = true;
    static const WCHAR coredll[] = {'c', 'o', 'r', 'e', 'd', 'l',
                                    'l', '.', 'd', 'l', 'l', 0};
    HANDLE module = ::GetModuleHandleW(coredll);
    if (module != nullptr) {
      codepage_api.mb_to_wide =
          reinterpret_cast<decltype(codepage_api.mb_to_wide)>(
              ::GetProcAddressA(module, "MultiByteToWideChar"));
      codepage_api.wide_to_mb =
          reinterpret_cast<decltype(codepage_api.wide_to_mb)>(
              ::GetProcAddressA(module, "WideCharToMultiByte"));
      codepage_api.present =
          codepage_api.mb_to_wide != nullptr &&
          codepage_api.wide_to_mb != nullptr;
    }
  }
  codepage_lock.unlock();
  return &codepage_api;
}

// CP437 high half, Unicode code points for bytes 0x80..0xFF.
const uint16_t CP437_HIGH[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,
    0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
    0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,
    0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
    0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B,
    0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4,
    0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,
    0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0};
// CP1252 0x80..0x9F (undefined slots map to the C1 control).
const uint16_t CP1252_HIGH[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178};

bool codepage_builtin(uint32_t cp) {
  return cp == 65001 || cp == 437 || cp == 1252 || cp == 28591 || cp == 0;
}

// Decode bytes to UTF-16 units.  Returns unit count or -1 when
// the codepage cannot be converted here.  Invalid sequences
// become U+FFFD, matching the crt UTF conversion policy.
int decode_bytes(uint32_t cp, const char *src, size_t len, uint16_t *dst,
                 size_t cap) {
  if (cp == 0)
    cp = 1252; // CP_ACP on this device class; stated, not hidden
  if (cp == 65001) {
    // Through the crt converter (NUL-terminated input).
    char *tmp = static_cast<char *>(heap_alloc(len + 1));
    if (tmp == nullptr)
      return -1;
    inline_memcpy(tmp, src, len);
    tmp[len] = '\0';
    size_t units = __wince_utf8_to_utf16(dst, cap, tmp);
    heap_free(tmp);
    return static_cast<int>(units < cap ? units : cap);
  }
  if (cp == 437 || cp == 1252 || cp == 28591) {
    size_t n = len < cap ? len : cap;
    for (size_t i = 0; i < n; ++i) {
      unsigned char b = static_cast<unsigned char>(src[i]);
      if (b < 0x80 || cp == 28591)
        dst[i] = b;
      else if (cp == 437)
        dst[i] = CP437_HIGH[b - 0x80];
      else
        dst[i] = b < 0xA0 ? CP1252_HIGH[b - 0x80] : b;
    }
    return static_cast<int>(n);
  }
  CodepageApi *api = resolve_codepage_api();
  if (!api->present)
    return -1;
  int rc = api->mb_to_wide(cp, 0, src, static_cast<int>(len), dst,
                           static_cast<int>(cap));
  return rc > 0 ? rc : -1;
}

// Encode UTF-16 units to bytes.  Returns byte count or -1.
// Unrepresentable units become '?' (the console input policy:
// a keystroke must not wedge the reader).
int encode_units(uint32_t cp, const uint16_t *src, size_t len, char *dst,
                 size_t cap) {
  if (cp == 0)
    cp = 1252;
  if (cp == 65001) {
    uint16_t *tmp = static_cast<uint16_t *>(
        heap_alloc((len + 1) * sizeof(uint16_t)));
    if (tmp == nullptr)
      return -1;
    inline_memcpy(tmp, src, len * sizeof(uint16_t));
    tmp[len] = 0;
    size_t bytes = __wince_utf16_to_utf8(dst, cap, tmp);
    heap_free(tmp);
    return static_cast<int>(bytes < cap ? bytes : cap);
  }
  if (cp == 437 || cp == 1252 || cp == 28591) {
    size_t out = 0;
    for (size_t i = 0; i < len && out < cap; ++i) {
      uint16_t u = src[i];
      char b = '?';
      if (u < 0x80)
        b = static_cast<char>(u);
      else if (cp == 28591 && u <= 0xFF)
        b = static_cast<char>(u);
      else if (cp == 437) {
        for (int j = 0; j < 128; ++j)
          if (CP437_HIGH[j] == u) {
            b = static_cast<char>(0x80 + j);
            break;
          }
      } else if (cp == 1252) {
        if (u >= 0xA0 && u <= 0xFF)
          b = static_cast<char>(u);
        else
          for (int j = 0; j < 32; ++j)
            if (CP1252_HIGH[j] == u) {
              b = static_cast<char>(0x80 + j);
              break;
            }
      }
      dst[out++] = b;
    }
    return static_cast<int>(out);
  }
  CodepageApi *api = resolve_codepage_api();
  if (!api->present)
    return -1;
  int rc = api->wide_to_mb(cp, 0, src, static_cast<int>(len), dst,
                           static_cast<int>(cap), "?", nullptr);
  return rc > 0 ? rc : -1;
}

bool codepage_usable(uint32_t cp) {
  if (codepage_builtin(cp))
    return true;
  uint16_t wide[4];
  return decode_bytes(cp, "A", 1, wide, 4) == 1 && wide[0] == 'A';
}

// --- screen layout ----------------------------------------------------------

int char_width(uint16_t u) {
  if (u < 0x20)
    return 0;
  // East Asian wide ranges (the common ones; a full wcwidth
  // table is the locale layer's business, not the sink's).
  if ((u >= 0x1100 && u <= 0x115F) || (u >= 0x2E80 && u <= 0x303E) ||
      (u >= 0x3041 && u <= 0x33FF) || (u >= 0x3400 && u <= 0x4DBF) ||
      (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0xA000 && u <= 0xA4CF) ||
      (u >= 0xAC00 && u <= 0xD7A3) || (u >= 0xF900 && u <= 0xFAFF) ||
      (u >= 0xFE30 && u <= 0xFE6F) || (u >= 0xFF00 && u <= 0xFF60) ||
      (u >= 0xFFE0 && u <= 0xFFE6))
    return 2;
  if (u >= 0x0300 && u <= 0x036F)
    return 0; // combining
  return 1;
}

void console_scroll_up(Console *con) {
  // Top line into scrollback, grid shifts up, bottom cleared.
  __wince_console_cell *dst =
      con->scrollback +
      static_cast<size_t>((con->sb_start + con->sb_count) %
                          CONSOLE_SCROLLBACK) *
          con->cols;
  inline_memcpy(dst, con->cells,
                static_cast<size_t>(con->cols) *
                    sizeof(__wince_console_cell));
  if (con->sb_count < CONSOLE_SCROLLBACK)
    ++con->sb_count;
  else
    con->sb_start = (con->sb_start + 1) % CONSOLE_SCROLLBACK;
  inline_memcpy(con->cells, con->cells + con->cols,
                static_cast<size_t>(con->cols) * (con->rows - 1) *
                    sizeof(__wince_console_cell));
  for (int x = 0; x < con->cols; ++x)
    con->cells[static_cast<size_t>(con->rows - 1) * con->cols + x] = {
        static_cast<uint16_t>(' '), con->attr};
}

void console_newline(Console *con) {
  con->cursor_x = 0;
  if (con->cursor_y + 1 >= con->rows)
    console_scroll_up(con);
  else
    ++con->cursor_y;
}

void console_put_unit(Console *con, uint16_t u) {
  int width = char_width(u);
  if (width == 0)
    return; // combining/control: no cell of its own
  if (con->cursor_x + width > con->cols)
    console_newline(con);
  size_t at = static_cast<size_t>(con->cursor_y) * con->cols + con->cursor_x;
  con->cells[at] = {u, con->attr};
  if (width == 2 && con->cursor_x + 1 < con->cols)
    con->cells[at + 1] = {0, con->attr}; // wide-char continuation
  con->cursor_x += width;
  if (con->cursor_x >= con->cols)
    console_newline(con);
}

void console_clear_range(Console *con, int x0, int y0, int x1, int y1) {
  for (int y = y0; y <= y1 && y < con->rows; ++y)
    for (int x = (y == y0 ? x0 : 0); x <= (y == y1 ? x1 : con->cols - 1) &&
                                      x < con->cols;
         ++x)
      if (x >= 0 && y >= 0)
        con->cells[static_cast<size_t>(y) * con->cols + x] = {
            static_cast<uint16_t>(' '), con->attr};
}

int esc_param(Console *con, int index, int fallback) {
  // Parameters are ';'-separated decimals in esc_params.
  int seen = 0;
  int value = 0;
  bool any = false;
  for (int i = 0; i <= con->esc_param_len; ++i) {
    char c = i < con->esc_param_len ? con->esc_params[i] : ';';
    if (c == ';') {
      if (seen == index)
        return any ? value : fallback;
      ++seen;
      value = 0;
      any = false;
    } else if (c >= '0' && c <= '9') {
      value = value * 10 + (c - '0');
      any = true;
    }
  }
  return fallback;
}

void console_apply_sgr(Console *con) {
  for (int i = 0;; ++i) {
    int code = esc_param(con, i, i == 0 ? 0 : -1);
    if (code < 0)
      break;
    uint16_t fg = con->attr & 0xF;
    uint16_t bg = (con->attr >> 4) & 0xF;
    uint16_t flags = con->attr & 0x700;
    if (code == 0) {
      fg = 7;
      bg = 0;
      flags = 0;
    } else if (code == 1)
      flags |= 0x100;
    else if (code == 4)
      flags |= 0x200;
    else if (code == 7)
      flags |= 0x400;
    else if (code == 22)
      flags &= ~0x100;
    else if (code == 24)
      flags &= ~0x200;
    else if (code == 27)
      flags &= ~0x400;
    else if (code >= 30 && code <= 37)
      fg = static_cast<uint16_t>(code - 30);
    else if (code == 39)
      fg = 7;
    else if (code >= 40 && code <= 47)
      bg = static_cast<uint16_t>(code - 40);
    else if (code == 49)
      bg = 0;
    else if (code >= 90 && code <= 97)
      fg = static_cast<uint16_t>(code - 90 + 8);
    else if (code >= 100 && code <= 107)
      bg = static_cast<uint16_t>(code - 100 + 8);
    con->attr = static_cast<uint16_t>(fg | (bg << 4) | flags);
    if (i > 16)
      break;
  }
}

void console_apply_csi(Console *con, char final_byte) {
  int n = esc_param(con, 0, 1);
  if (n <= 0)
    n = 1;
  switch (final_byte) {
  case 'A':
    con->cursor_y -= n;
    if (con->cursor_y < 0)
      con->cursor_y = 0;
    break;
  case 'B':
    con->cursor_y += n;
    if (con->cursor_y >= con->rows)
      con->cursor_y = con->rows - 1;
    break;
  case 'C':
    con->cursor_x += n;
    if (con->cursor_x >= con->cols)
      con->cursor_x = con->cols - 1;
    break;
  case 'D':
    con->cursor_x -= n;
    if (con->cursor_x < 0)
      con->cursor_x = 0;
    break;
  case 'E':
    con->cursor_x = 0;
    con->cursor_y += n;
    if (con->cursor_y >= con->rows)
      con->cursor_y = con->rows - 1;
    break;
  case 'F':
    con->cursor_x = 0;
    con->cursor_y -= n;
    if (con->cursor_y < 0)
      con->cursor_y = 0;
    break;
  case 'G':
    con->cursor_x = n - 1;
    if (con->cursor_x >= con->cols)
      con->cursor_x = con->cols - 1;
    if (con->cursor_x < 0)
      con->cursor_x = 0;
    break;
  case 'd':
    con->cursor_y = n - 1;
    if (con->cursor_y >= con->rows)
      con->cursor_y = con->rows - 1;
    if (con->cursor_y < 0)
      con->cursor_y = 0;
    break;
  case 'H':
  case 'f': {
    int row = esc_param(con, 0, 1);
    int col = esc_param(con, 1, 1);
    con->cursor_y = row - 1;
    con->cursor_x = col - 1;
    if (con->cursor_y < 0)
      con->cursor_y = 0;
    if (con->cursor_y >= con->rows)
      con->cursor_y = con->rows - 1;
    if (con->cursor_x < 0)
      con->cursor_x = 0;
    if (con->cursor_x >= con->cols)
      con->cursor_x = con->cols - 1;
    break;
  }
  case 'J': {
    int mode = esc_param(con, 0, 0);
    if (mode == 0)
      console_clear_range(con, con->cursor_x, con->cursor_y, con->cols - 1,
                          con->rows - 1);
    else if (mode == 1)
      console_clear_range(con, 0, 0, con->cursor_x, con->cursor_y);
    else if (mode == 2 || mode == 3) {
      console_clear_range(con, 0, 0, con->cols - 1, con->rows - 1);
      if (mode == 3) {
        con->sb_start = 0;
        con->sb_count = 0;
      }
    }
    break;
  }
  case 'K': {
    int mode = esc_param(con, 0, 0);
    if (mode == 0)
      console_clear_range(con, con->cursor_x, con->cursor_y, con->cols - 1,
                          con->cursor_y);
    else if (mode == 1)
      console_clear_range(con, 0, con->cursor_y, con->cursor_x,
                          con->cursor_y);
    else if (mode == 2)
      console_clear_range(con, 0, con->cursor_y, con->cols - 1,
                          con->cursor_y);
    break;
  }
  case 'm':
    console_apply_sgr(con);
    break;
  case 's':
    con->saved_x = con->cursor_x;
    con->saved_y = con->cursor_y;
    break;
  case 'u':
    con->cursor_x = con->saved_x;
    con->cursor_y = con->saved_y;
    break;
  default:
    break; // recognised shape, no screen effect (modes, queries)
  }
}

// Feed one decoded unit through the escape parser.  Caller holds
// console_lock.
void console_feed_unit(Console *con, uint16_t u) {
  switch (con->esc_state) {
  case 1: // ESC
    con->esc_state = 0;
    if (u == '[') {
      con->esc_state = 2;
      con->esc_param_len = 0;
      con->esc_private = false;
    } else if (u == ']') {
      con->esc_state = 3;
    } else if (u == '(' || u == ')' || u == '*' || u == '+') {
      con->esc_state = 4;
    } else if (u == '7') {
      con->saved_x = con->cursor_x;
      con->saved_y = con->cursor_y;
    } else if (u == '8') {
      con->cursor_x = con->saved_x;
      con->cursor_y = con->saved_y;
    } else if (u == 'c') { // RIS: full reset
      console_clear_range(con, 0, 0, con->cols - 1, con->rows - 1);
      con->cursor_x = con->cursor_y = 0;
      con->attr = 7;
    } else if (u == 'D') { // IND
      if (con->cursor_y + 1 >= con->rows)
        console_scroll_up(con);
      else
        ++con->cursor_y;
    } else if (u == 'E') { // NEL
      console_newline(con);
    } else if (u == 'M') { // RI
      if (con->cursor_y > 0)
        --con->cursor_y;
    }
    return;
  case 2: // CSI
    if (u >= 0x40 && u <= 0x7E) {
      con->esc_state = 0;
      console_apply_csi(con, static_cast<char>(u));
    } else if (u == '?') {
      con->esc_private = true;
    } else if (con->esc_param_len <
               static_cast<int>(sizeof(con->esc_params))) {
      con->esc_params[con->esc_param_len++] = static_cast<char>(u);
    }
    return;
  case 3: // OSC, until BEL or ST (ESC \)
    if (u == 0x07)
      con->esc_state = 0;
    else if (u == 0x1B)
      con->esc_state = 1;
    return;
  case 4: // charset designator: one byte
    con->esc_state = 0;
    return;
  default:
    break;
  }
  if (u == 0x1B) {
    con->esc_state = 1;
  } else if (u == '\n' || u == 0x0B || u == 0x0C) {
    console_newline(con);
  } else if (u == '\r') {
    con->cursor_x = 0;
  } else if (u == '\b') {
    if (con->cursor_x > 0)
      --con->cursor_x;
  } else if (u == '\t') {
    int next = (con->cursor_x + 8) & ~7;
    if (next >= con->cols)
      console_newline(con);
    else
      con->cursor_x = next;
  } else if (u >= 0x20 && u != 0x7F) {
    console_put_unit(con, u);
  }
}

} // namespace

// Open a virtual console as an fd.  which == 0 is the shared
// default console (what __wince_set_std_sink(CONSOLE) installs,
// so stdout and stderr land in one buffer); which == -1 creates
// a fresh console.  The fd is readable (fed input) and writable
// (screen).  Returns the fd or -1 with errno set.
extern "C" int __wince_console_open(int which) {
  console_lock.lock();
  uintptr_t id = 0;
  if (which == 0)
    id = console_default_locked();
  else if (which == -1)
    id = console_create_locked(false);
  else {
    console_lock.unlock();
    return fail_errno(EINVAL);
  }
  if (id == 0) {
    console_lock.unlock();
    return fail_errno(EMFILE);
  }
  consoles[id - 1].refcount++;
  console_lock.unlock();
  auto fd = fd_alloc_console(id);
  if (!fd.has_value()) {
    console_lock.lock();
    if (--consoles[id - 1].refcount == 0 && !consoles[id - 1].is_default) {
      heap_free(consoles[id - 1].cells);
      heap_free(consoles[id - 1].scrollback);
      consoles[id - 1] = Console{};
    }
    console_lock.unlock();
    return fail_errno(fd.error());
  }
  return fd.value();
}

// fd-table hooks (weakly referenced from fd.cpp).
extern "C" int64_t __wince_console_write(uintptr_t id, const void *buf,
                                         size_t count, int *error) {
  console_lock.lock();
  Console *con = console_of(id);
  if (con == nullptr) {
    console_lock.unlock();
    *error = EBADF;
    return -1;
  }
  uint32_t cp = con->codepage;
  console_lock.unlock();
  // Decode outside the lock (conversion may allocate), feed
  // inside it.  Chunked so a huge write does not allocate huge.
  const char *p = static_cast<const char *>(buf);
  size_t done = 0;
  while (done < count) {
    size_t chunk = count - done > 1024 ? 1024 : count - done;
    // Do not split a multi-byte sequence at the chunk edge for
    // UTF-8 / DBCS: back off over continuation/trail bytes.
    if (done + chunk < count) {
      size_t back = 0;
      while (back < 3 && chunk > 1 &&
             (static_cast<unsigned char>(p[done + chunk - 1 - back]) &
              0xC0) == 0x80)
        ++back;
      if (back > 0)
        chunk -= back;
    }
    uint16_t units[2048];
    int n = decode_bytes(cp, p + done, chunk, units, 2048);
    if (n < 0) {
      *error = EINVAL;
      return done > 0 ? static_cast<int64_t>(done) : -1;
    }
    console_lock.lock();
    con = console_of(id);
    if (con == nullptr) {
      console_lock.unlock();
      *error = EBADF;
      return -1;
    }
    for (int i = 0; i < n; ++i)
      console_feed_unit(con, units[i]);
    console_lock.unlock();
    done += chunk;
  }
  return static_cast<int64_t>(count);
}

extern "C" int64_t __wince_console_read(uintptr_t id, void *buf, size_t count,
                                        int nonblock, int *error) {
  for (;;) {
    console_lock.lock();
    Console *con = console_of(id);
    if (con == nullptr) {
      console_lock.unlock();
      *error = EBADF;
      return -1;
    }
    bool line_ready = true;
    if ((con->mode_in & 0x2u) != 0 && count > 0) {
      // ENABLE_LINE_INPUT: a read completes only once a line
      // terminator is queued (desktop ReadConsole semantics).
      line_ready = false;
      for (int i = 0; i < con->input_count; ++i) {
        uint16_t u = con->input[(con->input_head + i) % CONSOLE_INPUT_CAP];
        if (u == '\n' || u == '\r') {
          line_ready = true;
          break;
        }
      }
    }
    if ((con->input_count > 0 && line_ready) || count == 0) {
      uint32_t cp = con->codepage;
      uint16_t units[1024];
      int take = con->input_count < 1024 ? con->input_count : 1024;
      for (int i = 0; i < take; ++i)
        units[i] = con->input[(con->input_head + i) % CONSOLE_INPUT_CAP];
      console_lock.unlock();
      int bytes = encode_units(cp, units, static_cast<size_t>(take),
                               static_cast<char *>(buf), count);
      if (bytes < 0) {
        *error = EINVAL;
        return -1;
      }
      if (bytes == 0 && count > 0) {
        // The first unit needs more room than count allows.
        *error = EINVAL;
        return -1;
      }
      // Consume only the units that fit: re-encode incrementally
      // is overkill; count units by encoding prefixes is wrong
      // for DBCS, so consume by decoding the produced bytes.
      uint16_t back[1024];
      int consumed = decode_bytes(cp, static_cast<const char *>(buf),
                                  static_cast<size_t>(bytes), back, 1024);
      if (consumed <= 0)
        consumed = take;
      if (consumed > take)
        consumed = take;
      console_lock.lock();
      con = console_of(id);
      if (con != nullptr) {
        con->input_head = (con->input_head + consumed) % CONSOLE_INPUT_CAP;
        con->input_count -= consumed;
        if (con->input_count < 0)
          con->input_count = 0;
      }
      console_lock.unlock();
      return bytes;
    }
    console_lock.unlock();
    if (nonblock) {
      *error = EAGAIN;
      return -1;
    }
    ::Sleep(10); // no waitable object for the input queue
  }
}

extern "C" int __wince_console_close(uintptr_t id) {
  console_lock.lock();
  Console *con = console_of(id);
  if (con != nullptr && --con->refcount == 0 && !con->is_default) {
    heap_free(con->cells);
    heap_free(con->scrollback);
    *con = Console{};
    con->cols = CONSOLE_DEFAULT_COLS;
    con->rows = CONSOLE_DEFAULT_ROWS;
    con->attr = 7;
    con->codepage = 65001;
  }
  console_lock.unlock();
  return 0;
}

// Readiness for select/poll/epoll: write always, read when
// input is queued.  want/ready masks are 1=read, 2=write.
extern "C" int __wince_console_ready_fd(int fd, int want) {
  if (fd_kind(fd) != FdKind::VIRTUAL_CONSOLE)
    return 0;
  uintptr_t console_id = fd_console_id(fd);
  console_lock.lock();
  Console *con = console_of(console_id);
  int ready = 0;
  if (con != nullptr) {
    if ((want & 2) != 0)
      ready |= 2;
    if ((want & 1) != 0 && con->input_count > 0)
      ready |= 1;
  }
  console_lock.unlock();
  return ready;
}

// Feed input bytes (in the console codepage) to a console fd's
// read queue: keystrokes from a front end, or test input.
// Returns bytes accepted or -1 with errno set.  A full queue
// accepts a prefix (the return value says how much).
extern "C" int __wince_console_feed_input(int fd, const void *buf,
                                          size_t count) {
  if (fd_kind(fd) != FdKind::VIRTUAL_CONSOLE)
    return fail_errno(EBADF);
  uintptr_t id = fd_console_id(fd);
  console_lock.lock();
  Console *con = console_of(id);
  uint32_t cp = con != nullptr ? con->codepage : 65001;
  console_lock.unlock();
  if (con == nullptr)
    return fail_errno(EBADF);
  uint16_t units[2048];
  size_t done = 0;
  while (done < count) {
    size_t chunk = count - done > 1024 ? 1024 : count - done;
    int n = decode_bytes(cp, static_cast<const char *>(buf) + done, chunk,
                         units, 2048);
    if (n < 0)
      return done > 0 ? static_cast<int>(done) : fail_errno(EINVAL);
    console_lock.lock();
    con = console_of(id);
    if (con == nullptr) {
      console_lock.unlock();
      return fail_errno(EBADF);
    }
    int room = CONSOLE_INPUT_CAP - con->input_count;
    int take = n < room ? n : room;
    for (int i = 0; i < take; ++i)
      con->input[(con->input_head + con->input_count + i) %
                 CONSOLE_INPUT_CAP] = units[i];
    con->input_count += take;
    // ENABLE_ECHO_INPUT (0x4): fed keystrokes echo to the grid,
    // as a real console echoes typed input.  Only the accepted
    // prefix echoes.
    if ((con->mode_in & 0x4u) != 0)
      for (int i = 0; i < take; ++i)
        console_feed_unit(con, units[i]);
    console_lock.unlock();
    if (take < n)
      break; // queue full: report the accepted prefix
    done += chunk;
  }
  return static_cast<int>(done);
}

// Snapshot the screen grid.  Copies up to cap cells (row-major,
// cols per row) and reports the real geometry and cursor through
// the out parameters (any may be nullptr).  scrollback_offset
// lines above the screen are included at the top when > 0
// (clamped to what scrollback holds; the returned row count
// grows accordingly).  Returns rows copied or -1/errno.
extern "C" int __wince_console_snapshot(int fd, __wince_console_cell *cells,
                                        size_t cap, int *cols_out,
                                        int *rows_out, int *cursor_x_out,
                                        int *cursor_y_out,
                                        int scrollback_offset) {
  if (fd_kind(fd) != FdKind::VIRTUAL_CONSOLE)
    return fail_errno(EBADF);
  console_lock.lock();
  Console *con = console_of(fd_console_id(fd));
  if (con == nullptr) {
    console_lock.unlock();
    return fail_errno(EBADF);
  }
  int back = scrollback_offset;
  if (back < 0)
    back = 0;
  if (back > con->sb_count)
    back = con->sb_count;
  int total_rows = back + con->rows;
  if (cols_out != nullptr)
    *cols_out = con->cols;
  if (rows_out != nullptr)
    *rows_out = total_rows;
  if (cursor_x_out != nullptr)
    *cursor_x_out = con->cursor_x;
  if (cursor_y_out != nullptr)
    *cursor_y_out = con->cursor_y + back;
  size_t copied = 0;
  if (cells != nullptr) {
    for (int line = 0; line < back && copied < cap; ++line) {
      int index = (con->sb_start + con->sb_count - back + line) %
                  CONSOLE_SCROLLBACK;
      const __wince_console_cell *src =
          con->scrollback + static_cast<size_t>(index) * con->cols;
      for (int x = 0; x < con->cols && copied < cap; ++x)
        cells[copied++] = src[x];
    }
    size_t screen = static_cast<size_t>(con->cols) * con->rows;
    for (size_t i = 0; i < screen && copied < cap; ++i)
      cells[copied++] = con->cells[i];
  }
  console_lock.unlock();
  return total_rows;
}

extern "C" int __wince_console_resize(int fd, int cols, int rows) {
  if (fd_kind(fd) != FdKind::VIRTUAL_CONSOLE)
    return fail_errno(EBADF);
  if (cols < 10 || cols > 500 || rows < 3 || rows > 200)
    return fail_errno(EINVAL);
  console_lock.lock();
  Console *con = console_of(fd_console_id(fd));
  if (con == nullptr) {
    console_lock.unlock();
    return fail_errno(EBADF);
  }
  int old_cols = con->cols;
  int old_rows = con->rows;
  __wince_console_cell *old_cells = con->cells;
  __wince_console_cell *old_sb = con->scrollback;
  con->cols = cols;
  con->rows = rows;
  if (!console_alloc_grid(con)) {
    con->cols = old_cols;
    con->rows = old_rows;
    con->cells = old_cells;
    con->scrollback = old_sb;
    console_lock.unlock();
    return fail_errno(ENOMEM);
  }
  // Keep the overlapping top-left region; scrollback is dropped
  // (its line width no longer matches).
  int copy_rows = old_rows < rows ? old_rows : rows;
  int copy_cols = old_cols < cols ? old_cols : cols;
  for (int y = 0; y < copy_rows; ++y)
    for (int x = 0; x < copy_cols; ++x)
      con->cells[static_cast<size_t>(y) * cols + x] =
          old_cells[static_cast<size_t>(y) * old_cols + x];
  if (con->cursor_x >= cols)
    con->cursor_x = cols - 1;
  if (con->cursor_y >= rows)
    con->cursor_y = rows - 1;
  heap_free(old_cells);
  heap_free(old_sb);
  console_lock.unlock();
  return 0;
}

extern "C" int __wince_console_set_codepage(int fd, uint32_t codepage) {
  if (fd_kind(fd) != FdKind::VIRTUAL_CONSOLE)
    return fail_errno(EBADF);
  if (!codepage_usable(codepage))
    return fail_errno(EINVAL);
  console_lock.lock();
  Console *con = console_of(fd_console_id(fd));
  if (con == nullptr) {
    console_lock.unlock();
    return fail_errno(EBADF);
  }
  con->codepage = codepage;
  console_lock.unlock();
  return 0;
}

extern "C" int __wince_console_get_codepage(int fd, uint32_t *codepage_out) {
  if (fd_kind(fd) != FdKind::VIRTUAL_CONSOLE || codepage_out == nullptr)
    return fail_errno(EINVAL);
  console_lock.lock();
  Console *con = console_of(fd_console_id(fd));
  if (con == nullptr) {
    console_lock.unlock();
    return fail_errno(EBADF);
  }
  *codepage_out = con->codepage;
  console_lock.unlock();
  return 0;
}

extern "C" int __wince_console_clear(int fd) {
  if (fd_kind(fd) != FdKind::VIRTUAL_CONSOLE)
    return fail_errno(EBADF);
  console_lock.lock();
  Console *con = console_of(fd_console_id(fd));
  if (con == nullptr) {
    console_lock.unlock();
    return fail_errno(EBADF);
  }
  console_clear_range(con, 0, 0, con->cols - 1, con->rows - 1);
  con->cursor_x = con->cursor_y = 0;
  console_lock.unlock();
  return 0;
}

// --- std::os::wince::console contract over the default console ------------
// Attachment state: -1 = not yet determined (a spawned child
// inherits console-backed std slots through the descriptor, which
// is attachment; determine lazily from the slots), 0 detached,
// 1 attached.  Explicit attach/detach set it.
namespace {
int console_attached_state = -1;
bool std_slot_is_console(int which) {
  return fd_kind(which) == FdKind::VIRTUAL_CONSOLE;
}
bool console_is_attached_locked() {
  if (console_attached_state < 0) {
    console_attached_state =
        (std_slot_is_console(0) || std_slot_is_console(1) ||
         std_slot_is_console(2))
            ? 1
            : 0;
  }
  return console_attached_state == 1;
}
Console *default_console_locked() {
  uintptr_t id = console_default_locked();
  return id == 0 ? nullptr : console_of(id);
}
} // namespace

extern "C" int __wince_console_is_attached(void) {
  return console_is_attached_locked() ? 1 : 0;
}

extern "C" int __wince_console_attach(void) {
  if (console_is_attached_locked())
    return fail_errno(EALREADY);
  // Back every non-redirected std slot with the shared default
  // console.  The default synthetic sinks (null-in, debug-out,
  // /dev/tty) are "not redirected"; a file/pipe/socket/ext slot
  // is a redirection and stays.  A closed slot stays closed.
  for (int which = 0; which < 3; ++which) {
    int kind = sink_kind_of(which);
    if (kind == WINCE_SINK_NULL_IN || kind == WINCE_SINK_DEBUG_OUT ||
        kind == WINCE_SINK_DEV_TTY) {
      int rc = __wince_set_std_sink(which, WINCE_SINK_CONSOLE, nullptr);
      if (rc != 0)
        return rc; // errno set; slots already replaced stay (they
                   // are console-backed, attach is retryable only
                   // after detach -- stated, not hidden)
    }
  }
  console_lock.lock();
  Console *con = default_console_locked();
  if (con != nullptr && !con->modes_initialised) {
    // Desktop defaults: PROCESSED|LINE|ECHO input,
    // PROCESSED|WRAP_AT_EOL output.
    con->mode_in = 0x1u | 0x2u | 0x4u;
    con->mode_out = 0x1u | 0x2u;
    con->modes_initialised = true;
  }
  console_lock.unlock();
  console_attached_state = 1;
  return 0;
}

extern "C" int __wince_console_detach(void) {
  if (!console_is_attached_locked())
    return fail_errno(EINVAL);
  for (int which = 0; which < 3; ++which)
    if (std_slot_is_console(which))
      __wince_set_std_sink(which, WINCE_SINK_DEV_NULL, nullptr);
  console_attached_state = 0;
  return 0;
}

extern "C" int __wince_console_size(uint16_t *columns, uint16_t *rows) {
  if (columns == nullptr || rows == nullptr)
    return fail_errno(EFAULT);
  if (!console_is_attached_locked())
    return fail_errno(EINVAL);
  console_lock.lock();
  Console *con = default_console_locked();
  if (con == nullptr) {
    console_lock.unlock();
    return fail_errno(ENOMEM);
  }
  *columns = static_cast<uint16_t>(con->cols);
  *rows = static_cast<uint16_t>(con->rows);
  console_lock.unlock();
  return 0;
}

extern "C" int __wince_console_set_size(uint16_t columns, uint16_t rows) {
  if (!console_is_attached_locked())
    return fail_errno(EINVAL);
  // Same geometry limits as __wince_console_resize.
  int scratch = __wince_console_open(0);
  if (scratch < 0)
    return -1;
  int rc = __wince_console_resize(scratch, columns, rows);
  fd_close(scratch);
  return rc;
}

extern "C" int __wince_console_title(uint16_t *buf, size_t capacity) {
  if (!console_is_attached_locked())
    return fail_errno(EINVAL);
  console_lock.lock();
  Console *con = default_console_locked();
  if (con == nullptr) {
    console_lock.unlock();
    return fail_errno(ENOMEM);
  }
  size_t len = 0;
  while (len < 128 && con->title[len] != 0)
    ++len;
  size_t required = len + 1; // incl. NUL
  if (buf == nullptr || capacity < required) {
    console_lock.unlock();
    return static_cast<int>(required); // writes nothing
  }
  for (size_t i = 0; i < required; ++i)
    buf[i] = con->title[i];
  console_lock.unlock();
  return static_cast<int>(required);
}

extern "C" int __wince_console_set_title(const uint16_t *title) {
  if (title == nullptr)
    return fail_errno(EFAULT);
  if (!console_is_attached_locked())
    return fail_errno(EINVAL);
  size_t len = 0;
  while (title[len] != 0) {
    if (++len >= 128)
      return fail_errno(ENAMETOOLONG);
  }
  console_lock.lock();
  Console *con = default_console_locked();
  if (con == nullptr) {
    console_lock.unlock();
    return fail_errno(ENOMEM);
  }
  for (size_t i = 0; i <= len; ++i)
    con->title[i] = title[i];
  console_lock.unlock();
  return 0;
}

extern "C" int __wince_console_mode(int which, uint32_t *mode) {
  if (which < 0 || which > 2 || mode == nullptr)
    return fail_errno(EINVAL);
  if (!console_is_attached_locked())
    return fail_errno(EINVAL);
  console_lock.lock();
  Console *con = default_console_locked();
  if (con == nullptr) {
    console_lock.unlock();
    return fail_errno(ENOMEM);
  }
  *mode = which == 0 ? con->mode_in : con->mode_out;
  console_lock.unlock();
  return 0;
}

extern "C" int __wince_console_set_mode(int which, uint32_t mode) {
  if (which < 0 || which > 2)
    return fail_errno(EINVAL);
  if (!console_is_attached_locked())
    return fail_errno(EINVAL);
  // Known ENABLE_* bits.  Input: PROCESSED 0x1, LINE 0x2, ECHO
  // 0x4, WINDOW 0x8, MOUSE 0x10, INSERT 0x20, QUICK_EDIT 0x40,
  // EXTENDED_FLAGS 0x80, AUTO_POSITION 0x100, VIRTUAL_TERMINAL_
  // INPUT 0x200.  Output: PROCESSED 0x1, WRAP_AT_EOL 0x2,
  // VIRTUAL_TERMINAL_PROCESSING 0x4, DISABLE_NEWLINE_AUTO_RETURN
  // 0x8, LVB_GRID_WORLDWIDE 0x10.  Echo/line are honoured in
  // feed/read; VT processing is the grid parser's native mode;
  // the rest are recorded state with no device to apply to
  // (stated in CONTRACTS.md).  Unknown bits are EINVAL.
  uint32_t known = which == 0 ? 0x3FFu : 0x1Fu;
  if ((mode & ~known) != 0)
    return fail_errno(EINVAL);
  console_lock.lock();
  Console *con = default_console_locked();
  if (con == nullptr) {
    console_lock.unlock();
    return fail_errno(ENOMEM);
  }
  if (which == 0)
    con->mode_in = mode;
  else
    con->mode_out = mode;
  con->modes_initialised = true;
  console_lock.unlock();
  return 0;
}

extern "C" void *__wince_console_handle(int which) {
  (void)which;
  // The virtual console is a screen buffer in this process, not
  // a kernel object: there is no native handle to borrow, and
  // inventing one would be a fake.  Always nullptr.
  return nullptr;
}

// Weak pty query (ext.cpp): a pty end is a terminal too, and
// isatty must agree with this predicate for every fd kind.
extern "C" __attribute__((weak)) int __wince_ext_is_pty_fd(int fd);

extern "C" int __wince_fd_is_terminal(int fd) {
  if (!fd_is_open(fd))
    return 0;
  if (fd_kind(fd) == FdKind::VIRTUAL_CONSOLE)
    return 1;
  if (__wince_ext_is_pty_fd != nullptr)
    return __wince_ext_is_pty_fd(fd) ? 1 : 0;
  return 0;
}

// --- named synchronization objects (std::os::wince::sync) ------------------
// Native named kernel objects.  CE has no OpenMutexW/OpenEventW/
// OpenSemaphoreW in the verified coredll surface (api.h), so open
// is create-or-fail: Create*W on an existing name returns a handle
// to it with ERROR_ALREADY_EXISTS; if the object was newly created
// by the call, it is closed again and the open fails ENOENT.  The
// race (another process creating the name between the check and
// the close) can only turn a would-be ENOENT into a successful
// open of an object that exists by then -- stated, not hidden.
// A name of a different kind fails in Create*W itself
// (ERROR_INVALID_HANDLE -> EBADF via the errno table; reported as
// EINVAL here because the name, not a handle, is wrong).

namespace {
void *sync_create_finish(HANDLE handle, int *already_exists, bool open_only) {
  if (handle == nullptr) {
    int rc = last_errno();
    libc_errno = rc == EBADF ? EINVAL : rc;
    return nullptr;
  }
  bool existed = ::GetLastError() == ERROR_ALREADY_EXISTS;
  if (open_only && !existed) {
    ::CloseHandle(handle);
    libc_errno = ENOENT;
    return nullptr;
  }
  if (already_exists != nullptr)
    *already_exists = existed ? 1 : 0;
  return handle;
}
bool sync_name_valid(const uint16_t *name, bool required) {
  if (name == nullptr)
    return !required;
  return name[0] != 0;
}
} // namespace

extern "C" void *__wince_create_mutex(const uint16_t *name,
                                      int initial_owner,
                                      int *already_exists) {
  if (!sync_name_valid(name, false)) {
    libc_errno = EINVAL;
    return nullptr;
  }
  ::SetLastError(0);
  HANDLE h = ::CreateMutexW(nullptr, initial_owner != 0 ? 1 : 0,
                            reinterpret_cast<const WCHAR *>(name));
  return sync_create_finish(h, already_exists, false);
}
extern "C" void *__wince_open_mutex(const uint16_t *name) {
  if (!sync_name_valid(name, true)) {
    libc_errno = EINVAL;
    return nullptr;
  }
  ::SetLastError(0);
  HANDLE h = ::CreateMutexW(nullptr, 0,
                            reinterpret_cast<const WCHAR *>(name));
  return sync_create_finish(h, nullptr, true);
}
extern "C" void *__wince_create_event(const uint16_t *name, int manual_reset,
                                      int initial_state,
                                      int *already_exists) {
  if (!sync_name_valid(name, false)) {
    libc_errno = EINVAL;
    return nullptr;
  }
  ::SetLastError(0);
  HANDLE h = ::CreateEventW(nullptr, manual_reset != 0 ? 1 : 0,
                            initial_state != 0 ? 1 : 0,
                            reinterpret_cast<const WCHAR *>(name));
  return sync_create_finish(h, already_exists, false);
}
extern "C" void *__wince_open_event(const uint16_t *name) {
  if (!sync_name_valid(name, true)) {
    libc_errno = EINVAL;
    return nullptr;
  }
  ::SetLastError(0);
  HANDLE h = ::CreateEventW(nullptr, 0, 0,
                            reinterpret_cast<const WCHAR *>(name));
  return sync_create_finish(h, nullptr, true);
}
extern "C" void *__wince_create_semaphore(const uint16_t *name,
                                          int initial_count,
                                          int maximum_count,
                                          int *already_exists) {
  if (!sync_name_valid(name, false) || maximum_count <= 0 ||
      initial_count < 0 || initial_count > maximum_count) {
    libc_errno = EINVAL;
    return nullptr;
  }
  ::SetLastError(0);
  HANDLE h = ::CreateSemaphoreW(nullptr, initial_count, maximum_count,
                                reinterpret_cast<const WCHAR *>(name));
  return sync_create_finish(h, already_exists, false);
}
extern "C" void *__wince_open_semaphore(const uint16_t *name) {
  if (!sync_name_valid(name, true)) {
    libc_errno = EINVAL;
    return nullptr;
  }
  ::SetLastError(0);
  // Neutral counts: ignored when the object exists (the only
  // success path); the newly-created case is closed and failed.
  HANDLE h = ::CreateSemaphoreW(nullptr, 0, 1,
                                reinterpret_cast<const WCHAR *>(name));
  return sync_create_finish(h, nullptr, true);
}
extern "C" int __wince_wait_for_single_object(void *handle,
                                              uint32_t timeout_ms) {
  if (handle == nullptr)
    return fail_errno(EINVAL);
  DWORD rc = ::WaitForSingleObject(static_cast<HANDLE>(handle), timeout_ms);
  if (rc == WAIT_OBJECT_0)
    return 0;
  if (rc == WAIT_TIMEOUT)
    return 1;
  if (rc == 0x80u) // WAIT_ABANDONED: ownership acquired
    return 2;
  return fail_errno(last_errno());
}
extern "C" int __wince_release_mutex(void *handle) {
  if (handle == nullptr)
    return fail_errno(EINVAL);
  return ::ReleaseMutex(static_cast<HANDLE>(handle))
             ? 0
             : fail_errno(last_errno());
}
extern "C" int __wince_set_event(void *handle) {
  if (handle == nullptr)
    return fail_errno(EINVAL);
  // No SetEvent on CE: EventModify action 3 is set (api.h).
  return ::EventModify(static_cast<HANDLE>(handle), EVENT_SET)
             ? 0
             : fail_errno(last_errno());
}
extern "C" int __wince_reset_event(void *handle) {
  if (handle == nullptr)
    return fail_errno(EINVAL);
  return ::EventModify(static_cast<HANDLE>(handle), EVENT_RESET)
             ? 0
             : fail_errno(last_errno());
}
extern "C" int __wince_pulse_event(void *handle) {
  if (handle == nullptr)
    return fail_errno(EINVAL);
  return ::EventModify(static_cast<HANDLE>(handle), EVENT_PULSE)
             ? 0
             : fail_errno(last_errno());
}
extern "C" int __wince_release_semaphore(void *handle, int release_count,
                                         int *previous_count) {
  if (handle == nullptr || release_count <= 0)
    return fail_errno(EINVAL);
  int32_t previous = 0;
  if (!::ReleaseSemaphore(static_cast<HANDLE>(handle), release_count,
                          &previous))
    return fail_errno(last_errno());
  if (previous_count != nullptr)
    *previous_count = previous;
  return 0;
}

// --- cross-process SCM_RIGHTS broker --------------------------------------
//
// CE has no kernel fd passing and no WSADuplicateSocket, so a
// descriptor cannot cross a process boundary as a native object.
// The broker alternative: the sender describes each fd by kind
// (the spawn descriptor's vocabulary), writes the descriptions
// to a transfer file in the temp directory, and signals a named
// event; the receiver claims the oldest transfer file for the
// socket pair after receiving the message data and materialises
// fresh fds from the descriptions:
//
//   FILE      reopen the path with the sender's flags at the
//             sender's offset (sharing by path, as spawn does;
//             offsets then diverge -- stated limit)
//   DIR       reopen as a directory fd
//   NULL_DEV  reopen the device path (/dev/null, /dev/zero, ...)
//   NULL_IN / DEBUG_OUT / VIRTUAL_CONSOLE
//             fresh sink of the same kind (console codepage
//             carried; the buffer itself is per-process)
//   PIPE_FILE share the proxy files (same base)
//   SOCKET    a loopback splice proxy in the sender: the
//             receiver connects to it and holds a real socket;
//             bytes flow receiver <-> proxy <-> sent socket.
//             The sent socket itself never leaves its process.
//   EXT       ENOTSUP: epoll/eventfd/pty/... state has no
//             cross-process description; recreating an empty
//             object would be a different object wearing the
//             same fd, so the send fails honestly instead.
//
// Channel identity is the loopback port pair of the connected
// AF_UNIX socket (sender local port -> receiver local port),
// which both sides can read from getsockname/getpeername and
// which is unique among live connections.  Transfer files are
// named .wince-scm-<src>-<dst>-<seq>.tmp with a device-wide
// sequence (named mutex + counter file, the pid registry
// pattern), so FIFO order survives multiple senders.  The named
// event wince-scm-<src>-<dst> is the wakeup; the file is the
// authority (an event with no file, or a file with no event,
// both resolve by looking at the directory).  The sender writes
// the transfer file before the message data, so by the time the
// receiver's recv returns, the batch is claimable; a plain
// recv() that eats the data first leaves the batch for the next
// recvmsg, matching the same-process queue's stated ordering.

namespace {

[[maybe_unused]] constexpr uint32_t BROKER_CLOSE = 0;
[[maybe_unused]] constexpr uint32_t BROKER_NULL = 1;
[[maybe_unused]] constexpr uint32_t BROKER_DEBUG = 2;
[[maybe_unused]] constexpr uint32_t BROKER_FILE = 3;
[[maybe_unused]] constexpr uint32_t BROKER_PIPE = 4;
[[maybe_unused]] constexpr uint32_t BROKER_DIR = 5;
[[maybe_unused]] constexpr uint32_t BROKER_SOCKET_PROXY = 6;
[[maybe_unused]] constexpr uint32_t BROKER_CONSOLE = 7;

struct BrokerDesc {
  uint32_t kind = 0;
  int32_t flags = 0;
  int64_t offset = 0;
  uint32_t port = 0; // SOCKET_PROXY listen port / CONSOLE codepage
  char *path = nullptr;
};

// Runtime ws2 (no link-time import; see file header).
struct BrokerWs2 {
  int (*startup)(uint16_t, void *);
  uintptr_t (*socket)(int, int, int);
  int (*bind)(uintptr_t, const void *, int);
  int (*listen)(uintptr_t, int);
  uintptr_t (*accept)(uintptr_t, void *, int *);
  int (*connect)(uintptr_t, const void *, int);
  int (*send)(uintptr_t, const char *, int, int);
  int (*recv)(uintptr_t, char *, int, int);
  int (*closesocket)(uintptr_t);
  int (*getsockname)(uintptr_t, void *, int *);
  int (*getpeername)(uintptr_t, void *, int *);
  int (*shutdown)(uintptr_t, int);
  int (*ioctlsocket)(uintptr_t, int32_t, uint32_t *);
  int (*getlasterror)(void);
};
BrokerWs2 broker_ws2;
volatile int32_t broker_ws2_state = 0; // 0=uninit 1=busy 2=ready 3=failed

BrokerWs2 *resolve_broker_ws2() {
  if (broker_ws2_state == 2)
    return &broker_ws2;
  if (broker_ws2_state == 3)
    return nullptr;
  if (::InterlockedCompareExchange(&broker_ws2_state, 1, 0) != 0) {
    while (broker_ws2_state == 1)
      ::Sleep(0);
    return broker_ws2_state == 2 ? &broker_ws2 : nullptr;
  }
  static const WCHAR ws2_name[] = {'w', 's', '2', '.', 'd', 'l', 'l', 0};
  HANDLE module = ::LoadLibraryW(ws2_name);
  bool ok = module != nullptr;
  if (ok) {
    auto sym = [module](const char *name) {
      return ::GetProcAddressA(module, name);
    };
    broker_ws2.startup =
        reinterpret_cast<decltype(broker_ws2.startup)>(sym("WSAStartup"));
    broker_ws2.socket =
        reinterpret_cast<decltype(broker_ws2.socket)>(sym("socket"));
    broker_ws2.bind = reinterpret_cast<decltype(broker_ws2.bind)>(sym("bind"));
    broker_ws2.listen =
        reinterpret_cast<decltype(broker_ws2.listen)>(sym("listen"));
    broker_ws2.accept =
        reinterpret_cast<decltype(broker_ws2.accept)>(sym("accept"));
    broker_ws2.connect =
        reinterpret_cast<decltype(broker_ws2.connect)>(sym("connect"));
    broker_ws2.send = reinterpret_cast<decltype(broker_ws2.send)>(sym("send"));
    broker_ws2.recv = reinterpret_cast<decltype(broker_ws2.recv)>(sym("recv"));
    broker_ws2.closesocket = reinterpret_cast<decltype(broker_ws2.closesocket)>(
        sym("closesocket"));
    broker_ws2.getsockname =
        reinterpret_cast<decltype(broker_ws2.getsockname)>(sym("getsockname"));
    broker_ws2.getpeername =
        reinterpret_cast<decltype(broker_ws2.getpeername)>(sym("getpeername"));
    broker_ws2.shutdown =
        reinterpret_cast<decltype(broker_ws2.shutdown)>(sym("shutdown"));
    broker_ws2.ioctlsocket = reinterpret_cast<decltype(broker_ws2.ioctlsocket)>(
        sym("ioctlsocket"));
    broker_ws2.getlasterror =
        reinterpret_cast<decltype(broker_ws2.getlasterror)>(
            sym("WSAGetLastError"));
    ok = broker_ws2.startup && broker_ws2.socket && broker_ws2.bind &&
         broker_ws2.listen && broker_ws2.accept && broker_ws2.connect &&
         broker_ws2.send && broker_ws2.recv && broker_ws2.closesocket &&
         broker_ws2.getsockname && broker_ws2.getpeername &&
         broker_ws2.shutdown && broker_ws2.ioctlsocket &&
         broker_ws2.getlasterror;
  }
  if (ok) {
    static unsigned char wsadata[1024];
    ok = broker_ws2.startup(0x0202, wsadata) == 0 ||
         broker_ws2.startup(0x0101, wsadata) == 0;
  }
  ::InterlockedExchange(&broker_ws2_state, ok ? 2 : 3);
  return ok ? &broker_ws2 : nullptr;
}

struct SockaddrInMini {
  uint16_t family;
  uint16_t port; // network order
  uint32_t addr; // network order
  unsigned char zero[8];
};
uint16_t bswap16(uint16_t v) { return __builtin_bswap16(v); }

SockaddrInMini loopback_addr(int port) {
  SockaddrInMini addr{};
  addr.family = 2; // AF_INET
  addr.port = bswap16(static_cast<uint16_t>(port));
  addr.addr = __builtin_bswap32(0x7f000001u);
  return addr;
}

int socket_port(BrokerWs2 *ws2, uintptr_t sock, bool peer) {
  SockaddrInMini addr{};
  int len = sizeof(addr);
  int rc = peer ? ws2->getpeername(sock, &addr, &len)
                : ws2->getsockname(sock, &addr, &len);
  if (rc != 0)
    return -1;
  return bswap16(addr.port);
}

// "<temp>" as a resolved '/'-path, or nullptr.
bool broker_temp_dir(char *buf, size_t cap) {
  return temp_dir_path(buf, cap) != nullptr;
}

void append_str(char *buf, size_t cap, size_t *pos, const char *s) {
  while (*s != '\0' && *pos + 1 < cap)
    buf[(*pos)++] = *s++;
  buf[*pos] = '\0';
}
void append_uint(char *buf, size_t cap, size_t *pos, uint32_t v, int width) {
  char digits[12];
  int nd = 0;
  do {
    digits[nd++] = static_cast<char>('0' + v % 10);
    v /= 10;
  } while (v != 0);
  for (int i = nd; i < width && *pos + 1 < cap; ++i)
    buf[(*pos)++] = '0';
  while (nd > 0 && *pos + 1 < cap)
    buf[(*pos)++] = digits[--nd];
  buf[*pos] = '\0';
}

// Transfer-file path for a channel/sequence.  Caller frees.
char *broker_path(int src_port, int dst_port, uint32_t seq,
                  const char *suffix) {
  char dir[512];
  if (!broker_temp_dir(dir, sizeof(dir)))
    return nullptr;
  char name[96];
  size_t pos = 0;
  name[0] = '\0';
  append_str(name, sizeof(name), &pos, "/.wince-scm-");
  append_uint(name, sizeof(name), &pos, static_cast<uint32_t>(src_port), 0);
  append_str(name, sizeof(name), &pos, "-");
  append_uint(name, sizeof(name), &pos, static_cast<uint32_t>(dst_port), 0);
  append_str(name, sizeof(name), &pos, "-");
  append_uint(name, sizeof(name), &pos, seq, 10);
  append_str(name, sizeof(name), &pos, suffix);
  size_t dir_len = str_len(dir);
  size_t name_len = str_len(name);
  auto *out = static_cast<char *>(heap_alloc(dir_len + name_len + 1));
  if (out == nullptr)
    return nullptr;
  inline_memcpy(out, dir, dir_len);
  inline_memcpy(out + dir_len, name, name_len + 1);
  return out;
}

void broker_signal_event(int src_port, int dst_port) {
  char name[64];
  size_t pos = 0;
  name[0] = '\0';
  append_str(name, sizeof(name), &pos, "wince-scm-");
  append_uint(name, sizeof(name), &pos, static_cast<uint32_t>(src_port), 0);
  append_str(name, sizeof(name), &pos, "-");
  append_uint(name, sizeof(name), &pos, static_cast<uint32_t>(dst_port), 0);
  WCHAR wide[64];
  size_t units = __wince_utf8_to_utf16_len(name);
  if (units + 1 > 64)
    return;
  __wince_utf8_to_utf16(wide, units + 1, name);
  HANDLE event = ::CreateEventW(nullptr, 0 /* auto-reset */, 0, wide);
  if (event != nullptr) {
    ::EventModify(event, EVENT_SET);
    ::CloseHandle(event);
  }
}

// Device-wide sequence, pid-registry pattern.  Never returns 0.
uint32_t broker_next_seq() {
  static const WCHAR mutex_name[] = {'w', 'i', 'n', 'c', 'e', '-', 's',
                                     'c', 'm', '-', 's', 'e', 'q', 0};
  HANDLE mutex = ::CreateMutexW(nullptr, 0, mutex_name);
  bool held = false;
  if (mutex != nullptr) {
    DWORD rc = ::WaitForSingleObject(mutex, 3000);
    held = rc == WAIT_OBJECT_0 || rc == 0x80u;
  }
  uint32_t seq = 0;
  char dir[512];
  if (broker_temp_dir(dir, sizeof(dir))) {
    char path[600];
    size_t pos = 0;
    path[0] = '\0';
    append_str(path, sizeof(path), &pos, dir);
    append_str(path, sizeof(path), &pos, "/.wince-scm-seq");
    int error = 0;
    char *resolved = resolve_path(path, &error);
    if (resolved != nullptr) {
      WCHAR *wide = resolved_to_utf16(resolved, &error);
      heap_free(resolved);
      if (wide != nullptr) {
        HANDLE h = ::CreateFileW(wide, GENERIC_READ | GENERIC_WRITE,
                                 FILE_SHARE_RW, nullptr, OPEN_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        heap_free(wide);
        if (h != INVALID_HANDLE_VALUE) {
          char buf[32] = {};
          DWORD read = 0;
          uint32_t next = 1;
          if (::ReadFile(h, buf, sizeof(buf) - 1, &read, nullptr) &&
              read > 0) {
            uint32_t v = 0;
            bool any = false;
            for (DWORD i = 0; i < read && buf[i] >= '0' && buf[i] <= '9';
                 ++i) {
              v = v * 10 + static_cast<uint32_t>(buf[i] - '0');
              any = true;
            }
            if (any && v != 0 && v < 0xF0000000u)
              next = v;
          }
          seq = next;
          uint32_t following = next + 1;
          char out[32];
          size_t opos = 0;
          out[0] = '\0';
          append_uint(out, sizeof(out), &opos, following, 0);
          append_str(out, sizeof(out), &opos, "\n");
          ::SetFilePointer(h, 0, nullptr, FILE_BEGIN);
          DWORD written = 0;
          ::WriteFile(h, out, static_cast<DWORD>(opos), &written, nullptr);
          ::SetEndOfFile(h);
          ::CloseHandle(h);
        }
      }
    }
  }
  if (mutex != nullptr) {
    if (held)
      ::ReleaseMutex(mutex);
    ::CloseHandle(mutex);
  }
  if (seq == 0) {
    unsigned int r = 0;
    ::rand_s(&r);
    seq = 0x80000000u | ((::GetTickCount() ^ r) & 0x7FFFFFFFu);
    if (seq == 0)
      seq = 1;
  }
  return seq;
}

// --- socket splice proxy (sender side) ------------------------------------

struct SpliceProxy {
  BrokerWs2 *ws2;
  uintptr_t listener;
  int sent_fd; // dup'd slot owning the sent socket description
  uintptr_t sent_sock;
};

bool splice_send_all(BrokerWs2 *ws2, uintptr_t sock, const char *buf,
                     int len) {
  while (len > 0) {
    int n = ws2->send(sock, buf, len, 0);
    if (n <= 0) {
      if (ws2->getlasterror() == 10035) { // WSAEWOULDBLOCK
        ::Sleep(5);
        continue;
      }
      return false;
    }
    buf += n;
    len -= n;
  }
  return true;
}

void splice_set_nonblock(BrokerWs2 *ws2, uintptr_t sock, bool nonblock) {
  uint32_t arg = nonblock ? 1 : 0;
  ws2->ioctlsocket(sock, static_cast<int32_t>(WINCE_FIONBIO), &arg);
}

// -1 would-block, 0 EOF, -2 error, >0 bytes.
int splice_recv_poll(BrokerWs2 *ws2, uintptr_t sock, char *buf, int cap) {
  int n = ws2->recv(sock, buf, cap, 0);
  if (n > 0)
    return n;
  if (n == 0)
    return 0;
  return ws2->getlasterror() == 10035 ? -1 : -2;
}

DWORD splice_thread(void *param) {
  auto *proxy = static_cast<SpliceProxy *>(param);
  BrokerWs2 *ws2 = proxy->ws2;
  splice_set_nonblock(ws2, proxy->listener, true);
  uintptr_t accepted = ~uintptr_t(0);
  // Bounded accept wait: a receiver that never claims must not
  // leak the thread (and the dup'd fd) forever.
  for (int waited = 0; waited < 120000; waited += 25) {
    accepted = ws2->accept(proxy->listener, nullptr, nullptr);
    if (accepted != ~uintptr_t(0))
      break;
    if (ws2->getlasterror() != 10035)
      break;
    ::Sleep(25);
  }
  ws2->closesocket(proxy->listener);
  if (accepted != ~uintptr_t(0)) {
    splice_set_nonblock(ws2, accepted, true);
    splice_set_nonblock(ws2, proxy->sent_sock, true);
    bool from_peer = true;  // accepted -> sent
    bool from_sent = true;  // sent -> accepted
    char buf[4096];
    while (from_peer || from_sent) {
      bool moved = false;
      if (from_peer) {
        int n = splice_recv_poll(ws2, accepted, buf, sizeof(buf));
        if (n > 0) {
          moved = true;
          if (!splice_send_all(ws2, proxy->sent_sock, buf, n))
            from_peer = false;
        } else if (n == 0 || n == -2) {
          from_peer = false;
          ws2->shutdown(proxy->sent_sock, 1); // SD_SEND
        }
      }
      if (from_sent) {
        int n = splice_recv_poll(ws2, proxy->sent_sock, buf, sizeof(buf));
        if (n > 0) {
          moved = true;
          if (!splice_send_all(ws2, accepted, buf, n))
            from_sent = false;
        } else if (n == 0 || n == -2) {
          from_sent = false;
          ws2->shutdown(accepted, 1); // SD_SEND
        }
      }
      if (!moved)
        ::Sleep(5);
    }
    ws2->closesocket(accepted);
  }
  // The dup'd slot is the proxy's ownership of the sent
  // description; closing it may be the last reference.
  fd_close(proxy->sent_fd);
  heap_free(proxy);
  return 0;
}

// Start a splice proxy for a sent socket fd.  Returns the listen
// port or -errno.  The proxy holds a dup of the fd.
int broker_start_socket_proxy(int sent_fd, BrokerWs2 *ws2) {
  auto sock = fd_socket(sent_fd);
  if (!sock.has_value())
    return -sock.error();
  auto duped = fd_dup(sent_fd, 0, -1);
  if (!duped.has_value())
    return -duped.error();
  uintptr_t listener = ws2->socket(2 /* AF_INET */, 1 /* SOCK_STREAM */, 0);
  if (listener == ~uintptr_t(0)) {
    fd_close(duped.value());
    return -EIO;
  }
  SockaddrInMini addr = loopback_addr(0);
  bool ok = ws2->bind(listener, &addr, sizeof(addr)) == 0 &&
            ws2->listen(listener, 1) == 0;
  int port = ok ? socket_port(ws2, listener, false) : -1;
  auto *proxy = static_cast<SpliceProxy *>(heap_alloc(sizeof(SpliceProxy)));
  if (!ok || port <= 0 || proxy == nullptr) {
    ws2->closesocket(listener);
    fd_close(duped.value());
    heap_free(proxy);
    return -EIO;
  }
  proxy->ws2 = ws2;
  proxy->listener = listener;
  proxy->sent_fd = duped.value();
  proxy->sent_sock = sock.value();
  HANDLE thread =
      ::CreateThread(nullptr, 64 * 1024, &splice_thread, proxy, 0, nullptr);
  if (thread == nullptr) {
    ws2->closesocket(listener);
    fd_close(duped.value());
    heap_free(proxy);
    return -EAGAIN;
  }
  ::CloseHandle(thread);
  return port;
}

// Describe one fd for the transfer file.  0 or an errno value.
int broker_describe(int fd, BrokerDesc *out, BrokerWs2 *ws2) {
  out->kind = 0;
  out->flags = 0;
  out->offset = 0;
  out->port = 0;
  out->path = nullptr;
  switch (fd_kind(fd)) {
  case FdKind::FREE:
  case FdKind::RESERVED:
    return EBADF;
  case FdKind::EXT:
    return ENOTSUP;
  case FdKind::NULL_IN:
    out->kind = BROKER_NULL;
    out->path = str_dup("/dev/null");
    return out->path != nullptr ? 0 : ENOMEM;
  case FdKind::DEBUG_OUT:
    out->kind = BROKER_DEBUG;
    return 0;
  case FdKind::VIRTUAL_CONSOLE: {
    out->kind = BROKER_CONSOLE;
    uint32_t cp = 65001;
    __wince_console_get_codepage(fd, &cp);
    out->port = cp;
    return 0;
  }
  case FdKind::NULL_DEV: {
    const char *path = fd_path(fd);
    out->kind = BROKER_NULL;
    char *visible = path != nullptr ? visible_path_dup(path) : nullptr;
    out->path = visible != nullptr ? visible : str_dup("/dev/null");
    return out->path != nullptr ? 0 : ENOMEM;
  }
  case FdKind::DIR: {
    const char *path = fd_path(fd);
    if (path == nullptr)
      return EBADF;
    out->kind = BROKER_DIR;
    out->path = str_dup(path);
    return out->path != nullptr ? 0 : ENOMEM;
  }
  case FdKind::FILE: {
    const char *path = fd_path(fd);
    if (path == nullptr)
      return EBADF;
    auto flags = fd_flags(fd);
    out->kind = BROKER_FILE;
    out->flags = flags.has_value() ? flags.value() : O_RDWR_V;
    out->flags &= ~(O_CREAT_V | O_EXCL_V | O_TRUNC_V);
    if ((out->flags & O_APPEND_V) == 0) {
      auto pos = fd_seek(fd, 0, 1);
      if (pos.has_value())
        out->offset = pos.value();
    }
    out->path = str_dup(path);
    return out->path != nullptr ? 0 : ENOMEM;
  }
  case FdKind::PIPE_FILE: {
    const char *path = fd_path(fd);
    if (path == nullptr)
      return EBADF;
    out->kind = BROKER_PIPE;
    auto flags = fd_flags(fd);
    out->flags = flags.has_value() ? flags.value() : O_RDWR_V;
    out->path = str_dup(path);
    return out->path != nullptr ? 0 : ENOMEM;
  }
  case FdKind::SOCKET: {
    int port = broker_start_socket_proxy(fd, ws2);
    if (port < 0)
      return -port;
    out->kind = BROKER_SOCKET_PROXY;
    out->port = static_cast<uint32_t>(port);
    return 0;
  }
  }
  return EBADF;
}

// Materialise one description into a fresh fd.  fd or -errno.
int broker_materialise(const BrokerDesc &desc, BrokerWs2 *ws2) {
  switch (desc.kind) {
  case BROKER_NULL: {
    auto opened = fd_open_flags(
        AT_FDCWD_VALUE,
        desc.path != nullptr && desc.path[0] != '\0' ? desc.path
                                                     : "/dev/null",
        O_RDWR_V);
    return opened.has_value() ? opened.value() : -opened.error();
  }
  case BROKER_DEBUG: {
    auto opened = fd_open_debug();
    return opened.has_value() ? opened.value() : -opened.error();
  }
  case BROKER_CONSOLE: {
    int fd = __wince_console_open(-1);
    if (fd < 0)
      return -libc_errno;
    if (desc.port != 0)
      __wince_console_set_codepage(fd, desc.port);
    return fd;
  }
  case BROKER_DIR: {
    if (desc.path == nullptr)
      return -EINVAL;
    auto opened =
        fd_open_flags(AT_FDCWD_VALUE, desc.path, O_RDONLY_V | O_DIRECTORY_V);
    return opened.has_value() ? opened.value() : -opened.error();
  }
  case BROKER_FILE: {
    if (desc.path == nullptr)
      return -EINVAL;
    auto opened = fd_open_flags(AT_FDCWD_VALUE, desc.path, desc.flags);
    if (!opened.has_value())
      return -opened.error();
    if ((desc.flags & O_APPEND_V) == 0 && desc.offset > 0)
      fd_seek(opened.value(), desc.offset, 0);
    return opened.value();
  }
  case BROKER_PIPE: {
    if (desc.path == nullptr)
      return -EINVAL;
    bool readable = (desc.flags & O_ACCMODE_V) != O_WRONLY_V;
    bool writable = (desc.flags & O_ACCMODE_V) != O_RDONLY_V;
    auto opened =
        fd_alloc_pipe_file_ex(desc.path, false, readable, writable);
    return opened.has_value() ? opened.value() : -opened.error();
  }
  case BROKER_SOCKET_PROXY: {
    uintptr_t sock = ws2->socket(2, 1, 0);
    if (sock == ~uintptr_t(0))
      return -EIO;
    SockaddrInMini addr = loopback_addr(static_cast<int>(desc.port));
    if (ws2->connect(sock, &addr, sizeof(addr)) != 0) {
      ws2->closesocket(sock);
      return -ECONNREFUSED;
    }
    auto fd = fd_alloc_socket(sock, false);
    if (!fd.has_value()) {
      ws2->closesocket(sock);
      return -fd.error();
    }
    if (__wince_socket_mark_unix != nullptr)
      __wince_socket_mark_unix(fd.value());
    return fd.value();
  }
  default:
    return -EINVAL;
  }
}

struct ByteBuf {
  unsigned char *data = nullptr;
  size_t len = 0;
  size_t cap = 0;
  bool oom = false;
  bool append(const void *src, size_t n) {
    if (oom)
      return false;
    if (len + n > cap) {
      size_t next = cap == 0 ? 512 : cap * 2;
      while (next < len + n)
        next *= 2;
      auto *grown = static_cast<unsigned char *>(heap_alloc(next));
      if (grown == nullptr) {
        oom = true;
        return false;
      }
      if (data != nullptr) {
        inline_memcpy(grown, data, len);
        heap_free(data);
      }
      data = grown;
      cap = next;
    }
    inline_memcpy(data + len, src, n);
    len += n;
    return true;
  }
  bool u32(uint32_t v) { return append(&v, sizeof(v)); }
  bool i32(int32_t v) { return append(&v, sizeof(v)); }
  bool i64(int64_t v) { return append(&v, sizeof(v)); }
  bool str(const char *s) {
    uint32_t n = s == nullptr ? 0 : static_cast<uint32_t>(str_len(s));
    return u32(n) && (n == 0 || append(s, n));
  }
};

struct ByteReader {
  const unsigned char *data;
  size_t len;
  size_t pos = 0;
  bool ok = true;
  bool take(void *dst, size_t n) {
    if (!ok || pos + n > len) {
      ok = false;
      return false;
    }
    inline_memcpy(dst, data + pos, n);
    pos += n;
    return true;
  }
  uint32_t u32() {
    uint32_t v = 0;
    take(&v, sizeof(v));
    return v;
  }
  int32_t i32() {
    int32_t v = 0;
    take(&v, sizeof(v));
    return v;
  }
  int64_t i64() {
    int64_t v = 0;
    take(&v, sizeof(v));
    return v;
  }
  char *str() {
    uint32_t n = u32();
    if (!ok || n > 1024 * 1024)
      return nullptr;
    auto *out = static_cast<char *>(heap_alloc(n + 1));
    if (out == nullptr) {
      ok = false;
      return nullptr;
    }
    if (n > 0 && !take(out, n)) {
      heap_free(out);
      return nullptr;
    }
    out[n] = '\0';
    return out;
  }
};

bool broker_write_file(const char *path, const unsigned char *data,
                       size_t len) {
  auto fd = fd_open_flags(AT_FDCWD_VALUE, path,
                          O_WRONLY_V | O_CREAT_V | O_EXCL_V);
  if (!fd.has_value())
    return false;
  size_t done = 0;
  bool ok = true;
  while (done < len) {
    IoResult r = fd_write(fd.value(), data + done, len - done);
    if (r.error != 0 || r.value == 0) {
      ok = false;
      break;
    }
    done += r.value;
  }
  fd_close(fd.value());
  if (!ok)
    unlink_resolved(path);
  return ok;
}

// Transfer-file path for a key channel (the pipe-proxy base
// of an inherited AF_UNIX end): "<key>.scm-<seq>.tmp" beside
// the proxy files, which both processes already share.
// Caller frees.
char *broker_key_path(const char *key, uint32_t seq) {
  char suffix[32];
  size_t pos = 0;
  suffix[0] = '\0';
  append_str(suffix, sizeof(suffix), &pos, ".scm-");
  append_uint(suffix, sizeof(suffix), &pos, seq, 10);
  append_str(suffix, sizeof(suffix), &pos, ".tmp");
  size_t key_len = str_len(key);
  auto *out = static_cast<char *>(heap_alloc(key_len + pos + 1));
  if (out == nullptr)
    return nullptr;
  inline_memcpy(out, key, key_len);
  inline_memcpy(out + key_len, suffix, pos + 1);
  return out;
}

} // namespace

namespace {
// Shared prepare: describe + write the transfer file.  The
// channel is either the loopback port pair (key == nullptr)
// or a key path (inherited AF_UNIX end over a pipe proxy).
int broker_prepare_common(int src_port, int dst_port, const char *key,
                          const int *fds, int count, bool send_cred,
                          char **token_out) {
  *token_out = nullptr;
  BrokerWs2 *ws2 = resolve_broker_ws2();
  if (ws2 == nullptr)
    return ENOTSUP;
  BrokerDesc descs[16];
  int described = 0;
  int rc = 0;
  for (int i = 0; i < count && rc == 0; ++i) {
    rc = broker_describe(fds[i], &descs[i], ws2);
    if (rc == 0)
      ++described;
  }
  char *path = nullptr;
  if (rc == 0) {
    ByteBuf buf;
    buf.append("WSC1", 4);
    buf.i32(proc_self_pid());
    buf.u32(static_cast<uint32_t>(identity_euid()));
    buf.u32(static_cast<uint32_t>(identity_egid()));
    buf.u32(send_cred ? 1 : 0);
    buf.u32(static_cast<uint32_t>(count));
    for (int i = 0; i < count; ++i) {
      buf.u32(descs[i].kind);
      buf.i32(descs[i].flags);
      buf.i64(descs[i].offset);
      buf.u32(descs[i].port);
      buf.str(descs[i].path);
    }
    if (buf.oom) {
      rc = ENOMEM;
    } else {
      // Exclusive create; a sequence collision retries fresh.
      for (int attempt = 0; attempt < 8 && path == nullptr; ++attempt) {
        uint32_t seq = broker_next_seq();
        char *candidate = key != nullptr
                              ? broker_key_path(key, seq)
                              : broker_path(src_port, dst_port, seq,
                                            ".tmp");
        if (candidate == nullptr) {
          rc = ENOMEM;
          break;
        }
        if (broker_write_file(candidate, buf.data, buf.len))
          path = candidate;
        else
          heap_free(candidate);
      }
      if (path == nullptr && rc == 0)
        rc = EIO;
    }
    heap_free(buf.data);
  }
  for (int i = 0; i < described; ++i)
    heap_free(descs[i].path);
  if (rc != 0) {
    heap_free(path);
    return rc;
  }
  if (key == nullptr)
    broker_signal_event(src_port, dst_port);
  *token_out = path;
  return 0;
}
} // namespace

int broker_prepare(int fd, const int *fds, int count, bool send_cred,
                   char **token_out) {
  *token_out = nullptr;
  BrokerWs2 *ws2 = resolve_broker_ws2();
  if (ws2 == nullptr)
    return ENOTSUP;
  auto sock = fd_socket(fd);
  if (!sock.has_value())
    return sock.error();
  int src_port = socket_port(ws2, sock.value(), false);
  int dst_port = socket_port(ws2, sock.value(), true);
  if (src_port <= 0 || dst_port <= 0)
    return ENOTCONN; // broker needs a connected pair (see header)
  return broker_prepare_common(src_port, dst_port, nullptr, fds,
                               count, send_cred, token_out);
}

int broker_prepare_key(const char *key, const int *fds, int count,
                       bool send_cred, char **token_out) {
  *token_out = nullptr;
  if (key == nullptr || key[0] == '\0')
    return EINVAL;
  return broker_prepare_common(0, 0, key, fds, count, send_cred,
                               token_out);
}

void broker_rollback(char *token) {
  if (token == nullptr)
    return;
  unlink_resolved(token);
  heap_free(token);
}

namespace {

// Find the oldest transfer file in `dir` whose name starts
// with `prefix` and ends "-<10-digit seq>.tmp" (the seq is
// part of the prefix tail for the port channel, and follows
// ".scm-" for the key channel; either way the 10 digits right
// after `prefix` order the files).  Returns its path
// (caller frees) or nullptr.
char *broker_oldest_in(const char *dir, const char *prefix) {
  char pattern[768];
  size_t pos = 0;
  pattern[0] = '\0';
  append_str(pattern, sizeof(pattern), &pos, dir);
  append_str(pattern, sizeof(pattern), &pos, "/");
  append_str(pattern, sizeof(pattern), &pos, prefix);
  append_str(pattern, sizeof(pattern), &pos, "*.tmp");
  int error = 0;
  char *resolved = resolve_path(pattern, &error);
  if (resolved == nullptr)
    return nullptr;
  WCHAR *wide = resolved_to_utf16(resolved, &error);
  heap_free(resolved);
  if (wide == nullptr)
    return nullptr;
  FIND_DATA find;
  HANDLE search = ::FindFirstFileW(wide, &find);
  heap_free(wide);
  if (search == INVALID_HANDLE_VALUE)
    return nullptr;
  char best_name[256];
  best_name[0] = '\0';
  uint32_t best_seq = 0xFFFFFFFFu;
  size_t prefix_len = str_len(prefix);
  for (;;) {
    char name[256];
    __wince_utf16_to_utf8(name, sizeof(name), find.file_name);
    bool match = true;
    for (size_t i = 0; i < prefix_len; ++i)
      if (name[i] != prefix[i])
        match = false;
    if (match) {
      uint32_t seq = 0;
      bool digits = true;
      for (int i = 0; i < 10; ++i) {
        char c = name[prefix_len + i];
        if (c < '0' || c > '9') {
          digits = false;
          break;
        }
        seq = seq * 10 + static_cast<uint32_t>(c - '0');
      }
      if (digits && seq < best_seq) {
        best_seq = seq;
        size_t n = str_len(name);
        if (n + 1 <= sizeof(best_name))
          inline_memcpy(best_name, name, n + 1);
      }
    }
    if (!::FindNextFileW(search, &find))
      break;
  }
  ::FindClose(search);
  if (best_name[0] == '\0')
    return nullptr;
  size_t dir_len = str_len(dir);
  size_t name_len = str_len(best_name);
  auto *out = static_cast<char *>(heap_alloc(dir_len + 1 + name_len + 1));
  if (out == nullptr)
    return nullptr;
  inline_memcpy(out, dir, dir_len);
  out[dir_len] = '/';
  inline_memcpy(out + dir_len + 1, best_name, name_len + 1);
  return out;
}

char *broker_oldest(int src_port, int dst_port) {
  char dir[512];
  if (!broker_temp_dir(dir, sizeof(dir)))
    return nullptr;
  char prefix[64];
  size_t pos = 0;
  prefix[0] = '\0';
  append_str(prefix, sizeof(prefix), &pos, ".wince-scm-");
  append_uint(prefix, sizeof(prefix), &pos,
              static_cast<uint32_t>(src_port), 0);
  append_str(prefix, sizeof(prefix), &pos, "-");
  append_uint(prefix, sizeof(prefix), &pos,
              static_cast<uint32_t>(dst_port), 0);
  append_str(prefix, sizeof(prefix), &pos, "-");
  return broker_oldest_in(dir, prefix);
}

// Key channel: transfer files sit beside the proxy files,
// named "<key>.scm-<seq>.tmp".
char *broker_oldest_key(const char *key) {
  const char *slash = nullptr;
  for (const char *p = key; *p != '\0'; ++p)
    if (*p == '/')
      slash = p;
  if (slash == nullptr || slash == key)
    return nullptr;
  char dir[512];
  size_t dir_len = static_cast<size_t>(slash - key);
  if (dir_len + 1 > sizeof(dir))
    return nullptr;
  inline_memcpy(dir, key, dir_len);
  dir[dir_len] = '\0';
  char prefix[256];
  size_t pos = 0;
  prefix[0] = '\0';
  append_str(prefix, sizeof(prefix), &pos, slash + 1);
  append_str(prefix, sizeof(prefix), &pos, ".scm-");
  return broker_oldest_in(dir, prefix);
}

} // namespace

bool broker_pending(int fd) {
  BrokerWs2 *ws2 = resolve_broker_ws2();
  if (ws2 == nullptr)
    return false;
  auto sock = fd_socket(fd);
  if (!sock.has_value())
    return false;
  int dst_port = socket_port(ws2, sock.value(), false);
  int src_port = socket_port(ws2, sock.value(), true);
  if (src_port <= 0 || dst_port <= 0)
    return false;
  char *path = broker_oldest(src_port, dst_port);
  bool pending = path != nullptr;
  heap_free(path);
  return pending;
}

namespace {
// Claim one transfer file (takes ownership of `path`) and
// materialise its batch.  1 / 0 (lost the claim race) /
// -errno, as broker_claim.
int broker_claim_file(char *path, BrokerBatch *out, BrokerWs2 *ws2) {
  // Claim by rename: a second claimer (another thread recvmsg-ing
  // the same socket) then finds the next file or none.
  char claimed[640];
  size_t pos = 0;
  claimed[0] = '\0';
  append_str(claimed, sizeof(claimed), &pos, path);
  append_str(claimed, sizeof(claimed), &pos, ".claimed-");
  append_uint(claimed, sizeof(claimed), &pos,
              static_cast<uint32_t>(proc_self_pid()), 0);
  if (move_file_resolved(path, claimed) != 0) {
    heap_free(path);
    return 0; // lost the race; the winner delivers this batch
  }
  heap_free(path);
  auto file = fd_open_flags(AT_FDCWD_VALUE, claimed, O_RDONLY_V);
  if (!file.has_value()) {
    unlink_resolved(claimed);
    return -EIO;
  }
  size_t cap = 64 * 1024;
  size_t len = 0;
  auto *data = static_cast<unsigned char *>(heap_alloc(cap));
  if (data != nullptr) {
    for (;;) {
      if (len == cap)
        break;
      IoResult r = fd_read(file.value(), data + len, cap - len);
      if (r.error != 0 || r.value == 0)
        break;
      len += r.value;
    }
  }
  fd_close(file.value());
  unlink_resolved(claimed);
  if (data == nullptr)
    return -ENOMEM;
  ByteReader reader{data, len, 0, true};
  char magic[4] = {0, 0, 0, 0};
  reader.take(magic, 4);
  if (!reader.ok || magic[0] != 'W' || magic[1] != 'S' || magic[2] != 'C' ||
      magic[3] != '1') {
    heap_free(data);
    return -EINVAL;
  }
  out->cred_pid = reader.i32();
  out->cred_uid = reader.u32();
  out->cred_gid = reader.u32();
  out->has_cred = reader.u32() != 0;
  uint32_t count = reader.u32();
  if (!reader.ok || count > 16) {
    heap_free(data);
    return -EINVAL;
  }
  int rc = 1;
  for (uint32_t i = 0; i < count; ++i) {
    BrokerDesc desc;
    desc.kind = reader.u32();
    desc.flags = reader.i32();
    desc.offset = reader.i64();
    desc.port = reader.u32();
    desc.path = reader.str();
    if (!reader.ok) {
      heap_free(desc.path);
      rc = -EINVAL;
      break;
    }
    int materialised = broker_materialise(desc, ws2);
    heap_free(desc.path);
    if (materialised < 0) {
      // Discard the rest of the batch: partial delivery would
      // silently renumber the caller's fds.
      for (int j = 0; j < out->count; ++j)
        fd_close(out->fds[j]);
      out->count = 0;
      rc = materialised;
      break;
    }
    out->fds[out->count++] = materialised;
  }
  heap_free(data);
  return rc;
}

// Poll for the oldest transfer file on a channel, then claim
// it.  The sender wrote the file before the data, so it
// should already be visible; poll briefly for filesystem
// visibility.
int broker_claim_oldest(bool key_channel, int src_port, int dst_port,
                        const char *key, BrokerBatch *out) {
  *out = BrokerBatch{};
  BrokerWs2 *ws2 = resolve_broker_ws2();
  if (ws2 == nullptr)
    return 0;
  char *path = nullptr;
  for (int attempt = 0; attempt < 20 && path == nullptr; ++attempt) {
    path = key_channel ? broker_oldest_key(key)
                       : broker_oldest(src_port, dst_port);
    if (path == nullptr)
      ::Sleep(5);
  }
  if (path == nullptr)
    return 0;
  return broker_claim_file(path, out, ws2);
}
} // namespace

int broker_claim(int fd, BrokerBatch *out) {
  *out = BrokerBatch{};
  BrokerWs2 *ws2 = resolve_broker_ws2();
  if (ws2 == nullptr)
    return 0;
  auto sock = fd_socket(fd);
  if (!sock.has_value())
    return 0;
  int dst_port = socket_port(ws2, sock.value(), false);
  int src_port = socket_port(ws2, sock.value(), true);
  if (src_port <= 0 || dst_port <= 0)
    return 0;
  return broker_claim_oldest(false, src_port, dst_port, nullptr, out);
}

int broker_claim_key(const char *key, BrokerBatch *out) {
  *out = BrokerBatch{};
  if (key == nullptr || key[0] == '\0')
    return 0;
  return broker_claim_oldest(true, 0, 0, key, out);
}


// --- spawn extension attachment -------------------------------------------
//
// The extension pointer rides in SpawnAttr::reserved1[1]
// (reserved1[0] is creation_flags).  Validation happens here for
// shape and again in proc_spawn for state-dependent rules
// (privilege, file-action collisions), because identity and the
// action list can change between set and spawn.

extern "C" int __wince_posix_spawnattr_set_ext(
    void *attr, const __wince_spawn_ext *ext) {
  if (attr == nullptr)
    return EINVAL;
  auto *spawn_attr = static_cast<SpawnAttr *>(attr);
  if (ext == nullptr) {
    spawn_attr->reserved1[1] = nullptr;
    return 0;
  }
  if (ext->size < sizeof(uint32_t) * 2)
    return EINVAL;
  constexpr uint32_t KNOWN = WINCE_SPAWN_EXT_SHOW_WINDOW |
                             WINCE_SPAWN_EXT_RAW_CMDLINE |
                             WINCE_SPAWN_EXT_QUOTE_MODE |
                             WINCE_SPAWN_EXT_ASYNC_PIPES |
                             WINCE_SPAWN_EXT_UID | WINCE_SPAWN_EXT_GID |
                             WINCE_SPAWN_EXT_GROUPS | WINCE_SPAWN_EXT_CHROOT |
                             WINCE_SPAWN_EXT_PRE_EXEC;
  if ((ext->flags & ~KNOWN) != 0)
    return EINVAL;
  auto has = [ext](uint32_t flag, size_t field_end) {
    return (ext->flags & flag) != 0 && ext->size >= field_end;
  };
  if (has(WINCE_SPAWN_EXT_SHOW_WINDOW,
          offsetof(__wince_spawn_ext, show_window) + sizeof(int32_t)) &&
      (ext->show_window < 0 || ext->show_window > 11))
    return EINVAL;
  if (has(WINCE_SPAWN_EXT_RAW_CMDLINE,
          offsetof(__wince_spawn_ext, raw_command_line) +
              sizeof(const char *)) &&
      ext->raw_command_line == nullptr)
    return EINVAL;
  if (has(WINCE_SPAWN_EXT_QUOTE_MODE,
          offsetof(__wince_spawn_ext, quote_mode) + sizeof(int32_t)) &&
      (ext->quote_mode < 0 || ext->quote_mode > 3))
    return EINVAL;
  if (has(WINCE_SPAWN_EXT_ASYNC_PIPES,
          offsetof(__wince_spawn_ext, async_pipe_mask) + sizeof(uint32_t)) &&
      (ext->async_pipe_mask & ~7u) != 0)
    return EINVAL;
  if (has(WINCE_SPAWN_EXT_UID,
          offsetof(__wince_spawn_ext, uid) + sizeof(int32_t)) && ext->uid < 0)
    return EINVAL;
  if (has(WINCE_SPAWN_EXT_GID,
          offsetof(__wince_spawn_ext, gid) + sizeof(int32_t)) && ext->gid < 0)
    return EINVAL;
  if (has(WINCE_SPAWN_EXT_GROUPS,
          offsetof(__wince_spawn_ext, group_count) + sizeof(uint32_t))) {
    if (ext->group_count > 32 ||
        (ext->group_count > 0 && ext->groups == nullptr))
      return EINVAL;
    for (uint32_t i = 0; i < ext->group_count; ++i)
      if (ext->groups[i] < 0)
        return EINVAL;
  }
  if (has(WINCE_SPAWN_EXT_CHROOT,
          offsetof(__wince_spawn_ext, chroot_path) + sizeof(const char *)) &&
      (ext->chroot_path == nullptr || ext->chroot_path[0] == '\0'))
    return EINVAL;
  if (has(WINCE_SPAWN_EXT_PRE_EXEC,
          offsetof(__wince_spawn_ext, pre_exec_count) + sizeof(uint32_t))) {
    if (ext->pre_exec_count > 64 ||
        (ext->pre_exec_count > 0 && ext->pre_exec == nullptr))
      return EINVAL;
    for (uint32_t i = 0; i < ext->pre_exec_count; ++i) {
      const __wince_pre_exec_action &action = ext->pre_exec[i];
      switch (action.type) {
      case WINCE_PRE_EXEC_CHDIR:
      case WINCE_PRE_EXEC_CHROOT:
      case WINCE_PRE_EXEC_SETENV:
      case WINCE_PRE_EXEC_UNSETENV:
        if (action.s == nullptr || action.s[0] == '\0')
          return EINVAL;
        break;
      case WINCE_PRE_EXEC_SETUID:
      case WINCE_PRE_EXEC_SETGID:
        if (action.a < 0)
          return EINVAL;
        break;
      case WINCE_PRE_EXEC_SETGROUPS:
        if (action.group_count > 32 ||
            (action.group_count > 0 && action.groups == nullptr))
          return EINVAL;
        for (uint32_t j = 0; j < action.group_count; ++j)
          if (action.groups[j] < 0)
            return EINVAL;
        break;
      case WINCE_PRE_EXEC_UMASK:
        if (action.a < 0 || action.a > 0777)
          return EINVAL;
        break;
      case WINCE_PRE_EXEC_CLOSE:
        if (action.a < 0 || action.a >= MAX_FDS)
          return EINVAL;
        break;
      case WINCE_PRE_EXEC_DUP2:
        if (action.a < 0 || action.a >= MAX_FDS || action.b < 0 ||
            action.b >= MAX_FDS)
          return EINVAL;
        break;
      default:
        return EINVAL;
      }
    }
  }
  spawn_attr->reserved1[1] = const_cast<__wince_spawn_ext *>(ext);
  return 0;
}

extern "C" const __wince_spawn_ext *__wince_posix_spawnattr_get_ext(
    const void *attr) {
  if (attr == nullptr)
    return nullptr;
  return static_cast<const __wince_spawn_ext *>(
      static_cast<const SpawnAttr *>(attr)->reserved1[1]);
}

} // namespace complete
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
