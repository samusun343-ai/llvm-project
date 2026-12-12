//===-- WinCE fd table ------------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX fd layer over WinCE file handles: internal paths are UTF-8
// with '/' separators, converted to UTF-16 with '\\' separators at
// the CreateFileW boundary.  WinCE has no current directory, so one
// is emulated here (initially the executable's directory, set by
// crt0 via __wince_libc_init).  Relative paths join it; "." and ".."
// are folded lexically during resolution, so the stored cwd is
// always a normalised '/'-separated absolute path.
//
// fd 0 reads EOF and fd 1/2 write to OutputDebugStringW by default
// (WinCE has no stdio handles; GetStdHandle does not exist here).
// stdio_set_file() redirects any of them to a real file, which is
// the QEMU result-file mechanism.
//
// Stage L1 scope: regular files plus the std fds.  Directory fds,
// socket fds, dup refcounts, record locks and the unlink-to-trash
// emulation from libc-min/src/file.c arrive with the POSIX/socket
// stages (design/libc-migration.md L3/L5); the table layout and
// limits already match the final form.
//
// Wrappers return errno values; they never set libc_errno.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_FD_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_FD_H

#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/error_or.h"
#include "src/__support/macros/config.h"

#include <stddef.h>
#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {

// Fixed-size fd table, 1024 entries: OPEN_MAX, sysconf(_SC_OPEN_MAX)
// and FD_SETSIZE all agree at 1024 in the final surface, so every fd
// the table can hand out (0..1023) is selectable and pollable.
inline constexpr int MAX_FDS = 1024;
inline constexpr size_t MAX_PATH_UTF8 = 1024;

enum class FdKind : uint8_t {
  FREE = 0,
  FILE,
  DEBUG_OUT,
  NULL_IN,
  // DIR and SOCKET arrive with stages L3/L5.
};

enum class OpenAccess : uint8_t { READ, WRITE, RDWR };

// Disposition mirrors the fopen mode / open flags distinction the
// caller has already decoded.
enum class OpenDisposition : uint8_t {
  EXISTING,       // must exist ("r")
  CREATE_TRUNCATE, // create or truncate ("w")
  CREATE_APPEND,   // create if needed, append ("a")
  CREATE_EXCLUSIVE, // create, fail if exists ("x")
};

struct IoResult {
  size_t value;
  int error; // errno value, 0 on success
};

// Initialise the table and cwd from the module path (UTF-8, may be
// nullptr).  Called from __wince_libc_init (startup/wince).
void fd_init(const char *module_path_utf8);
// Close every open fd.  Called from __wince_libc_fini.
void fd_fini();

// Resolve a UTF-8 path against the emulated cwd into a normalised
// absolute '/'-path.  Caller frees with heap_free.  On error returns
// nullptr and stores an errno value in *error.
char *resolve_path(const char *path, int *error);
// Convert a resolved '/'-path to a NUL-terminated UTF-16 '\\'-path.
// Caller frees with heap_free.
WCHAR *resolved_to_utf16(const char *resolved, int *error);

// Open a regular file.  Returns the fd or an errno value.
ErrorOr<int> fd_open(const char *path, OpenAccess access,
                     OpenDisposition disposition, bool append);
IoResult fd_read(int fd, void *buf, size_t count);
IoResult fd_write(int fd, const void *buf, size_t count);
// whence: 0=SEEK_SET, 1=SEEK_CUR, 2=SEEK_END (POSIX values).
ErrorOr<int64_t> fd_seek(int fd, int64_t offset, int whence);
// Returns 0 or an errno value.  The slot is freed either way.
int fd_close(int fd);
bool fd_is_open(int fd);
bool fd_readable(int fd);
bool fd_writable(int fd);

// Remove a file, or an empty directory (remove() semantics).
// Returns 0 or an errno value.  Removing a file this process holds
// open is not emulated yet: the trash-directory unlink emulation
// from libc-min arrives with the POSIX stage (L3), so DeleteFileW
// sharing violations surface as errno here.
int remove_path(const char *path);
// Rename, replacing an existing destination file when the OS
// refuses to move over it (POSIX rename semantics for files).
// Returns 0 or an errno value.
int rename_path(const char *old_path, const char *new_path);

// Redirect a std fd (0..2) to a real file.  mode: 0=read,
// 1=write/truncate, 2=write/append (same contract as libc-min's
// __wince_stdio_set_file).  Returns 0 or an errno value; on failure
// the std fd is left intact.
int stdio_set_file(int fd, const char *path_utf8, int mode);

// Current emulated cwd (normalised '/'-path, never nullptr after
// fd_init; "/" before it).
const char *cwd();
// Set the emulated cwd from a UTF-8 path (resolved against the old
// cwd).  Returns 0 or an errno value.  Existence is not checked here;
// the chdir entrypoint validates before calling this (stage L3).
int set_cwd(const char *path);

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_FD_H
