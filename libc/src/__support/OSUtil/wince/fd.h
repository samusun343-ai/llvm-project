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
// Stage L3 completes the table (design/libc-migration.md): directory
// fds (path-backed), socket fds (ws2 reached through weak hooks so
// file-only programs do not pull ws2 in; the socket layer itself is
// stage L5), dup refcounts, process-local record/flock locks, and
// the unlink-to-trash emulation (CE CreateFileW has no
// FILE_SHARE_DELETE, so unlink of an open file renames it into a
// per-volume trash directory and deletes it on last close).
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
inline constexpr int AT_FDCWD_VALUE = -100;

// open flag values: identical to the public fcntl.h macros
// (include/llvm-libc-macros/wince/fcntl-macros.h) and to libc-min.
inline constexpr int O_RDONLY_V = 0x0000;
inline constexpr int O_WRONLY_V = 0x0001;
inline constexpr int O_RDWR_V = 0x0002;
inline constexpr int O_ACCMODE_V = 0x0003;
inline constexpr int O_CREAT_V = 0x0040;
inline constexpr int O_EXCL_V = 0x0080;
inline constexpr int O_TRUNC_V = 0x0200;
inline constexpr int O_APPEND_V = 0x0400;
inline constexpr int O_NONBLOCK_V = 0x0800;
inline constexpr int O_BINARY_V = 0x8000; // accepted, no-op
inline constexpr int O_TEXT_V = 0x4000;   // accepted, no-op
inline constexpr int O_DIRECTORY_V = 0x10000;
inline constexpr int O_NOFOLLOW_V = 0x20000; // do not follow link markers
inline constexpr int O_CLOEXEC_V = 0x80000;  // recorded, no exec

enum class FdKind : uint8_t {
  FREE = 0,
  // Claimed by alloc_fd() under the fd-table lock while the
  // allocating thread fills the entry in.  Not an open fd:
  // fd_is_open() is false and I/O on it is EBADF.  Without the
  // claim, two threads opening concurrently could be handed
  // the same slot and overwrite each other's entry (handle,
  // path and refcount), corrupting the heap on close.
  RESERVED,
  FILE,
  DEBUG_OUT,
  NULL_IN,
  DIR,
  SOCKET,
  // /dev/null and /dev/zero: readable (EOF / zero bytes) and
  // writable (discard).  The stored path distinguishes the
  // synthesised devices (/dev/null, /dev/zero, /dev/full,
  // /dev/urandom, /dev/random, /dev/tty).
  NULL_DEV,
  // Extension objects (epoll/eventfd/inotify/timerfd/signalfd/
  // kqueue/mqueue/pty) owned by ext.cpp; `sock` holds the ext
  // object id.  Reached through weak hooks so programs that use
  // none of them do not pull ext.cpp in.
  EXT,
  // Spawn pipe proxy, child side: a pipe end whose cross-process
  // leg is a pair of temp files (<base>.in / <base>.out plus EOF
  // markers), because SOCKETs cannot cross processes on CE and
  // a child that initialises ws2 while the parent holds a
  // listening socket wedges on this device (measured).  The fd
  // itself reads/writes the files directly; no socket, no copy
  // thread in the child.  `path` is the proxy base.
  PIPE_FILE,
  // Virtual console sink (complete.cpp): a screen buffer with
  // codepage conversion.  `sock` holds the console id + 1.
  // Reached through weak hooks like EXT, so programs that never
  // open a console do not pull complete.cpp in through the fd
  // table (the spawn/identity paths reference it directly).
  VIRTUAL_CONSOLE,
};

enum class OpenAccess : uint8_t { READ, WRITE, RDWR };

// Disposition mirrors the fopen mode / open flags distinction the
// caller has already decoded.
enum class OpenDisposition : uint8_t {
  EXISTING,         // must exist ("r")
  CREATE_TRUNCATE,  // create or truncate ("w")
  CREATE_APPEND,    // create if needed, append ("a")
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
// Same, relative to a directory fd (AT_FDCWD_VALUE means the cwd).
char *resolve_at(int dirfd, const char *path, int *error);
// Convert a resolved '/'-path to a NUL-terminated UTF-16 '\\'-path.
// Caller frees with heap_free.
WCHAR *resolved_to_utf16(const char *resolved, int *error);
// Verify every component of a path (as written, before lexical
// folding) exists and non-final components are directories; chdir
// and realpath need this because resolution itself is lexical.
// Returns 0 or an errno value.
int validate_components(const char *path);

// Open a regular file (stdio/File backend form).  Returns the fd
// or an errno value.
ErrorOr<int> fd_open(const char *path, OpenAccess access,
                     OpenDisposition disposition, bool append);
// Open with POSIX flags (O_*_V values), relative to dirfd.
// Directory opens yield path-backed DIR fds.
ErrorOr<int> fd_open_flags(int dirfd, const char *path, int flags);
IoResult fd_read(int fd, void *buf, size_t count);
IoResult fd_write(int fd, const void *buf, size_t count);
// Positioned I/O: regular files only (ESPIPE elsewhere, EISDIR on
// directories), save/seek/transfer/restore; O_APPEND pwrite appends.
IoResult fd_pread(int fd, void *buf, size_t count, int64_t offset);
IoResult fd_pwrite(int fd, const void *buf, size_t count, int64_t offset);
// whence: 0=SEEK_SET, 1=SEEK_CUR, 2=SEEK_END (POSIX values).
ErrorOr<int64_t> fd_seek(int fd, int64_t offset, int whence);
// Returns 0 or an errno value.  The slot is freed either way.
int fd_close(int fd);
bool fd_is_open(int fd);
bool fd_readable(int fd);
bool fd_writable(int fd);
FdKind fd_kind(int fd);
HANDLE fd_handle(int fd);    // nullptr unless FILE
// First FILE fd backed by `handle`, or -1.  Used by the std-handle
// replacement so a handle the table already owns is dup2'd (shared
// description) instead of duplicated natively.
int fd_for_handle(HANDLE handle);
// Duplicate a native handle within this process; nullptr + *error
// (errno value) on failure.  See fd.cpp: the desktop pseudo-handle
// form of DuplicateHandle is measured EBADF on this device, so
// file handles known to the fd layer are duplicated by reopening,
// and only foreign handles fall through to a native attempt.
HANDLE duplicate_handle(HANDLE handle, int *error);
const char *fd_path(int fd); // resolved path or nullptr
ErrorOr<int> fd_flags(int fd);
bool fd_nonblock(int fd);
int fd_set_nonblock(int fd, bool nonblock); // 0 or errno

// Duplicate oldfd onto the lowest free slot >= minfd, or exactly
// exactfd when >= 0.  Slots share the description via a refcount.
ErrorOr<int> fd_dup(int oldfd, int minfd, int exactfd);

// F_SETFL: only O_NONBLOCK/O_APPEND are mutable.
int fd_setfl(int fd, int flags);
// Record locks, process-local with POSIX self-semantics: type is
// F_RDLCK/F_WRLCK/F_UNLCK (0/1/2), start already absolute.
int fd_record_lock(int fd, int type, int64_t start, int64_t len);
// BSD flock: operation is LOCK_SH/EX/UN (|LOCK_NB), values 1/2/8/4.
int fd_flock(int fd, int operation);
// lockf: cmd F_ULOCK0/F_LOCK1/F_TLOCK2/F_TEST3; len relative to
// the current offset.  0 or errno.
int fd_lockf(int fd, int cmd, int64_t len);

// Opt-in spawn/fd tracing for wedge diagnosis: when the
// WINCE_TRACE_FILE environment variable names a file, the
// process layer appends one line per event ("<tick> <event>
// <a> <b>") with raw handle I/O (no heap, no fd table).
// Off by default; the fd layer reaches it through a weak
// reference so file-only programs do not pull process.cpp.
void wince_trace(const char *event, int32_t a, int32_t b);

// Allocate a fresh DEBUG_OUT fd (spawn descriptor application
// needs one even when fd 1/2 have been redirected).
ErrorOr<int> fd_open_debug();

// Socket fds (stage L5 plugs the ws2 side in through weak hooks;
// a SOCKET fd can only exist when that layer is linked).
ErrorOr<int> fd_alloc_socket(uintptr_t sock, bool nonblock);
// Allocate a PIPE_FILE fd for spawn descriptor application.
// `base` is the resolved proxy-file base path; the fd is
// readable and writable (a pipe end is bidirectional here: the
// parent proxy bridges both directions).
ErrorOr<int> fd_alloc_pipe_file(const char *base);
// Pipe-file end with explicit direction/access.  reversed=false is
// the child side (reads <base>.in, writes <base>.out, EOF marker
// <base>.out.eof on close); reversed=true is the parent side of an
// async spawn pipe (reads <base>.out, writes <base>.in, EOF marker
// <base>.in.eof on close).  readable/writable are the fd's access;
// a write-only end still holds the read handle internally so the
// data files stay open, it just reports EBADF on read.
ErrorOr<int> fd_alloc_pipe_file_ex(const char *base, bool reversed,
                                   bool readable, bool writable);
// Allocate a VIRTUAL_CONSOLE fd for console `id` (complete.cpp).
ErrorOr<int> fd_alloc_console(uintptr_t console_id);
// Console id + 1 behind a VIRTUAL_CONSOLE fd, 0 otherwise.
uintptr_t fd_console_id(int fd);
// Poll/select readiness for PIPE_FILE fds (other kinds: the
// caller decides).  write=true asks writability (always true
// for a live pipe end).
bool fd_pipe_ready(int fd, bool write);
// A PIPE_FILE that is an inherited connected AF_UNIX socket
// end (spawn descriptor port=1): sendmsg/recvmsg broker
// ancillary data over the proxy base path instead of
// reporting ENOTSOCK.  Plain pipe-proxy ends (stdio, async
// pipes) are not marked and keep pipe semantics.
void fd_mark_pipe_unix(int fd);
bool fd_pipe_unix(int fd);
ErrorOr<uintptr_t> fd_socket(int fd);
// shutdown() state for socket fds: after SHUT_RD, reads report EOF
// (ws2 recv would fail with ENOTCONN instead); after SHUT_WR,
// writes report EPIPE.
// VirtualQuery walk: is [buf, buf+count) committed and accessible?
// WinCE faults (and wedges) on bad user buffers instead of
// returning an error, so entrypoints validate and report EFAULT.
bool buffer_accessible(const void *buf, size_t count, bool writable);
void fd_mark_shutdown(int fd, int how);
bool fd_shutdown_rd(int fd);
bool fd_shutdown_wr(int fd);

// Directory fds: allocate one owning a copy of a resolved path,
// and detach one for fdopendir (hands the path to the caller,
// who frees it with heap_free).
ErrorOr<int> open_dir_fd(const char *resolved);
int detach_dir_fd(int fd, char **path_out); // 0 or errno

// POSIX unlink of an already-resolved path, with trash emulation
// for files this process holds open.  0 or an errno value.
int unlink_resolved(const char *resolved);
// MoveFileW of already-resolved paths with sharing backoff and
// fd-path retargeting.  0 or an errno value.
int move_file_resolved(const char *old_resolved, const char *new_resolved);

// Remove a file, or an empty directory (remove() semantics).
int remove_path(const char *path);
// POSIX rename: same-path succeeds, file-over-file replaces (the
// destination is unlinked first, trash-emulated when open, after
// checking the source exists so a doomed rename keeps it).
int rename_path(const char *old_path, const char *new_path);
int rename_at(int olddirfd, const char *old_path, int newdirfd,
              const char *new_path);

// Redirect a std fd (0..2) to a real file.  mode: 0=read,
// 1=write/truncate, 2=write/append.  On failure the std fd is
// left intact.  Returns 0 or an errno value.
int stdio_set_file(int fd, const char *path_utf8, int mode);

// Extension fds (see FdKind::EXT).  fd_alloc_ext takes ownership
// of nothing; `path` is copied when non-null.
ErrorOr<int> fd_alloc_ext(uintptr_t ext_id, int flags, bool readable,
                          bool writable, const char *path);
ErrorOr<uintptr_t> fd_ext_id(int fd);

// chroot: absolute paths resolve under the root prefix; ".." is
// clamped at the root during normalisation.  The cwd itself is
// not changed by chroot (POSIX), so relative paths through an
// outside cwd can still escape, exactly as on POSIX.  The root
// is "/" until chroot_path succeeds.  Spawn descriptors and
// descriptor files always carry real (unprefixed) paths.
int chroot_path(const char *path); // 0 or errno
const char *root_prefix();         // "/" or "/some/dir"
// Strip the root prefix for display (getcwd/realpath): returns a
// heap copy the caller frees, "/" when the path is the root or
// outside it.
char *visible_path_dup(const char *resolved);
// True when `resolved` names the synthesised path `special`
// ("/dev/null" etc.) either literally or under the chroot root.
bool is_special_path(const char *resolved, const char *special);
// Marker-file classification for mkfifo/AF_UNIX rendezvous files:
// 0 = ordinary, 1 = fifo marker, 2 = unix-socket marker.  Reads
// the file header; used by stat so S_IFIFO/S_IFSOCK show up in
// any process, not just the creator.
int marker_kind(const char *resolved);
// Link markers (kind 3 symlink, 4 hard link): creation, target
// read, and target resolution against the link's directory.
int symlink_create_resolved(const char *target, const char *resolved);
// Declared target kind form (__wince_symlink): is_dir is recorded
// in the marker header so a dangling link still knows its kind.
int symlink_create_resolved_kind(const char *target, const char *resolved,
                                 bool is_dir);
bool symlink_is_dir_resolved(const char *resolved);
int hardlink_create_resolved(const char *target, const char *resolved);
int link_read_resolved(const char *resolved, char *target, size_t cap);
char *link_target_resolved(const char *resolved, const char *target,
                           int *error);
// mkfifo backing: create the rendezvous marker file at an
// already-resolved path.  0 or errno (EEXIST when present).
int fifo_create_resolved(const char *resolved);
// Temporary directory as a resolved '/'-path (GetTempPathW, else
// the cwd).  Writes into buf; returns buf or nullptr.
char *temp_dir_path(char *buf, size_t cap);

// Current emulated cwd (normalised '/'-path; "/" before fd_init).
// This is the real path; getcwd strips the chroot prefix.
const char *cwd();
// Validate and set the emulated cwd.  Returns 0 or an errno value.
int chdir_path(const char *path);
int set_cwd(const char *path); // unvalidated form (init)

// access(): mode is F_OK/R_OK/W_OK/X_OK values 0/4/2/1.
int access_at(int dirfd, const char *path, int mode);

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_FD_H
