//===-- WinCE sysroot base contracts (complete layer) -----------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Contracts that complete the os::wince surface on top of the fd /
// process / socket / ext layers, kept in one place so the existing
// files only gain the minimal hooks:
//
//   - virtual identity (uid/gid/groups): one state, owned here,
//     read by ext.cpp's getuid family and written by the spawn
//     descriptor applier, so a spawned child's virtual ids are
//     what getuid()/getgid()/getgroups() report in that child.
//   - std-fd sink kinds and __wince_set_std_fd / __wince_set_std_sink.
//   - __wince_set_file_attributes (native attributes by fd or path).
//   - the virtual console sink: a screen buffer with codepage
//     conversion, reached as an fd (FdKind::VIRTUAL_CONSOLE).
//   - cross-process SCM_RIGHTS broker: descriptor-kind descriptions
//     in a transfer file plus a named event, for AF_UNIX peers that
//     are not in this process (socket.cpp keeps the same-process
//     queue).  See complete.cpp for the protocol.
//   - the spawn extension structure attached to posix_spawnattr_t
//     through __wince_posix_spawnattr_set_ext (process.cpp applies
//     it; the child-relevant part travels at the descriptor tail).
//
// The extern "C" structures below are the FFI contract with
// std::os::wince; their layouts are fixed and versioned by the
// size field where one is present.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_COMPLETE_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_COMPLETE_H

#include "src/__support/macros/config.h"

#include <stddef.h>
#include <stdint.h>

extern "C" {

// --- std-fd sink kinds ----------------------------------------------------
// Returned by __wince_fd_sink_kind / __wince_std_fd_sink_kind and
// accepted by __wince_set_std_sink (the subset marked there).
enum __wince_sink_kind {
  WINCE_SINK_UNKNOWN = 0,
  WINCE_SINK_CLOSED = 1,       // fd not open
  WINCE_SINK_NULL_IN = 2,      // default stdin: reads EOF
  WINCE_SINK_DEBUG_OUT = 3,    // default stdout/stderr: OutputDebugStringW
  WINCE_SINK_FILE = 4,         // regular file handle
  WINCE_SINK_DIRECTORY = 5,    // path-backed directory fd
  WINCE_SINK_SOCKET = 6,       // ws2 socket fd
  WINCE_SINK_PIPE = 7,         // spawn pipe-proxy / async-pipe end
  WINCE_SINK_DEV_NULL = 8,     // /dev/null
  WINCE_SINK_DEV_ZERO = 9,     // /dev/zero
  WINCE_SINK_DEV_FULL = 10,    // /dev/full
  WINCE_SINK_DEV_URANDOM = 11, // /dev/urandom or /dev/random
  WINCE_SINK_DEV_TTY = 12,     // /dev/tty (debug sink / EOF source)
  WINCE_SINK_CONSOLE = 13,     // virtual console (complete.cpp)
  WINCE_SINK_EXT = 14,         // epoll/eventfd/pty/... extension object
  WINCE_SINK_OTHER = 15,       // open, but none of the above
};

// --- spawn extension ------------------------------------------------------
// Attached with __wince_posix_spawnattr_set_ext(attr, ext).  The
// caller owns the structure and everything it points at; both must
// stay alive until posix_spawn[p] returns.  `size` is the caller's
// sizeof(__wince_spawn_ext); smaller (older) sizes are accepted and
// the missing tail reads as zero, larger sizes are accepted and the
// unknown tail is ignored, so the structure can grow append-only.
enum __wince_spawn_ext_flags {
  WINCE_SPAWN_EXT_SHOW_WINDOW = 1u << 0,  // show_window is meaningful
  WINCE_SPAWN_EXT_RAW_CMDLINE = 1u << 1,  // raw_command_line replaces argv
  WINCE_SPAWN_EXT_QUOTE_MODE = 1u << 2,   // quote_mode is meaningful
  WINCE_SPAWN_EXT_ASYNC_PIPES = 1u << 3,  // async_pipe_mask is meaningful
  WINCE_SPAWN_EXT_UID = 1u << 4,          // uid is meaningful
  WINCE_SPAWN_EXT_GID = 1u << 5,          // gid is meaningful
  WINCE_SPAWN_EXT_GROUPS = 1u << 6,       // groups/group_count meaningful
  WINCE_SPAWN_EXT_CHROOT = 1u << 7,       // chroot_path is meaningful
  WINCE_SPAWN_EXT_PRE_EXEC = 1u << 8,     // pre_exec/pre_exec_count meaningful
};

// Command-line quoting for argv[1..] (ignored with RAW_CMDLINE).
enum __wince_spawn_quote_mode {
  WINCE_SPAWN_QUOTE_DEFAULT = 0, // quote only when needed (crt splitter rules)
  WINCE_SPAWN_QUOTE_ALWAYS = 1,  // quote every token
  WINCE_SPAWN_QUOTE_NEVER = 2,   // join verbatim with single spaces
  WINCE_SPAWN_QUOTE_ESCAPE = 3,  // backslash-escape space/quote/backslash,
                                 // no surrounding quotes (foreign parsers)
};

// One pre-exec action, applied in the child by libc init, in array
// order, after the descriptor's cwd/env/fd/identity/chroot state.
// `a`/`b` are the integer arguments, `s` the string argument
// (copied into the descriptor), `groups` only for SETGROUPS.
enum __wince_pre_exec_type {
  WINCE_PRE_EXEC_CHDIR = 1,     // s = directory (inside chroot if set)
  WINCE_PRE_EXEC_CHROOT = 2,    // s = new root; then chdir("/") is implied
                                // only if a later CHDIR does not follow
  WINCE_PRE_EXEC_SETUID = 3,    // a = uid (r=e=s)
  WINCE_PRE_EXEC_SETGID = 4,    // a = gid (r=e=s)
  WINCE_PRE_EXEC_SETGROUPS = 5, // groups/group_count
  WINCE_PRE_EXEC_UMASK = 6,     // a = mask (0..0777)
  WINCE_PRE_EXEC_SETENV = 7,    // s = "KEY=value"
  WINCE_PRE_EXEC_UNSETENV = 8,  // s = "KEY"
  WINCE_PRE_EXEC_CLOSE = 9,     // a = fd
  WINCE_PRE_EXEC_DUP2 = 10,     // a = oldfd, b = newfd
};

struct __wince_pre_exec_action {
  uint32_t type;
  int32_t a;
  int32_t b;
  const char *s;
  const int32_t *groups;
  uint32_t group_count;
  uint32_t reserved;
};

struct __wince_spawn_ext {
  uint32_t size;
  uint32_t flags;
  int32_t show_window;           // SW_* value 0..11 (STARTF_USESHOWWINDOW)
  const char *raw_command_line;  // UTF-8, verbatim; the spawn descriptor
                                 // trailer is appended after one space
  int32_t quote_mode;            // enum __wince_spawn_quote_mode
  uint32_t async_pipe_mask;      // bit i: create a pipe for std fd i; the
                                 // parent end is returned below.  Must not
                                 // collide with a file action on that fd.
  int32_t async_pipe_parent_fd[3]; // out: parent fd or -1 (spawn writes)
  int32_t uid;                   // virtual uid for the child (r=e=s)
  int32_t gid;                   // virtual gid for the child (r=e=s)
  const int32_t *groups;         // virtual supplementary groups
  uint32_t group_count;          // <= 32
  const char *chroot_path;       // child root (UTF-8); cwd is re-based
                                 // inside it (see process.cpp)
  const struct __wince_pre_exec_action *pre_exec;
  uint32_t pre_exec_count;       // <= 64
  uint32_t reserved;
};

// --- virtual console ------------------------------------------------------
// One cell of the screen buffer, as copied out by
// __wince_console_snapshot: a UTF-16 code unit plus attributes
// (fg 0..15 in bits 0..3, bg 0..15 in bits 4..7, bold bit 8,
// underline bit 9, reverse bit 10).
struct __wince_console_cell {
  uint16_t ch;
  uint16_t attr;
};

// Implemented in complete.cpp; see there for conventions
// (0/-1+errno unless noted).
int __wince_fd_sink_kind(int fd);
int __wince_std_fd_sink_kind(int std_fd);
int __wince_set_std_fd(int std_fd, int source_fd);
int __wince_set_std_sink(int std_fd, int kind, const char *path);
// OS-layer fd-or-path form.  The two-argument
// __wince_set_file_attributes(path, attributes) name is the rust
// contract (contracts.h); this form is _ex to avoid the collision.
int __wince_set_file_attributes_ex(int fd, const char *path,
                                   uint32_t attributes);
uint32_t __wince_get_file_attributes(int fd, const char *path);
int __wince_console_open(int which);
int __wince_console_feed_input(int fd, const void *buf, size_t count);
int __wince_console_snapshot(int fd, struct __wince_console_cell *cells,
                             size_t cap, int *cols_out, int *rows_out,
                             int *cursor_x_out, int *cursor_y_out,
                             int scrollback_offset);
int __wince_console_resize(int fd, int cols, int rows);
int __wince_console_set_codepage(int fd, uint32_t codepage);
int __wince_console_get_codepage(int fd, uint32_t *codepage_out);
int __wince_console_clear(int fd);
int __wince_posix_spawnattr_set_ext(void *attr,
                                    const struct __wince_spawn_ext *ext);
const struct __wince_spawn_ext *__wince_posix_spawnattr_get_ext(
    const void *attr);

} // extern "C"

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace complete {

// --- virtual identity -----------------------------------------------------
// r/e/s uid and gid plus supplementary groups.  Initially all zero
// with groups {0} (the single-user device).  The setters implement
// POSIX privilege rules against the virtual ids: euid 0 may set
// anything; otherwise only the r/e/s values may be selected.
// All return 0 or an errno value.
int32_t identity_ruid();
int32_t identity_euid();
int32_t identity_suid();
int32_t identity_rgid();
int32_t identity_egid();
int32_t identity_sgid();
int identity_setuid(int32_t uid);
int identity_setgid(int32_t gid);
int identity_seteuid(int32_t uid);
int identity_setegid(int32_t gid);
int identity_setreuid(int32_t ruid, int32_t euid);
int identity_setregid(int32_t rgid, int32_t egid);
int identity_setresuid(int32_t ruid, int32_t euid, int32_t suid);
int identity_setresgid(int32_t rgid, int32_t egid, int32_t sgid);
int identity_getgroups(int size, int32_t *list); // count or -errno
int identity_setgroups(size_t size, const int32_t *list);
int identity_initgroups(const char *user, int32_t group);
// Unconditional install (spawn descriptor applier, child side):
// r/e are set as given and s follows e (the WSPX tail carries no
// saved ids), groups replaced.
void identity_install(int32_t ruid, int32_t euid, int32_t rgid, int32_t egid,
                      const int32_t *groups, size_t group_count);
// Exact snapshot/install including saved ids (partial layer's
// Identity view and the WSP2 descriptor blob forward here: there
// is exactly one identity state, owned by complete.cpp).
struct IdentitySnapshot {
  int32_t ruid, euid, suid, rgid, egid, sgid;
  int32_t groups[32];
  uint32_t ngroups;
};
IdentitySnapshot identity_snapshot();
void identity_install_full(const IdentitySnapshot &id);

// --- cross-process SCM_RIGHTS broker --------------------------------------
// socket.cpp calls broker_prepare when sendmsg carries ancillary
// data for an AF_UNIX peer that is not in this process, then sends
// the data, then broker_rollback on failure (broker_commit is a
// no-op marker for symmetry/readability at the call site is not
// needed; the transfer file is the commitment).  recvmsg calls
// broker_claim after a successful receive; it materialises the
// oldest pending batch for this socket pair, if any.
struct BrokerBatch {
  int fds[16];
  int count = 0;
  bool has_cred = false;
  int32_t cred_pid = 0;
  uint32_t cred_uid = 0;
  uint32_t cred_gid = 0;
};
// 0 or an errno value.  On success *token_out owns a heap string
// naming the transfer file (pass to broker_rollback or free with
// heap_free after the data went out).
int broker_prepare(int fd, const int *fds, int count, bool send_cred,
                   char **token_out);
// Key channel: the pipe-proxy base of an inherited AF_UNIX
// socket end (spawn descriptor port=1).  The child end is a
// pipe-file fd with no socket and no port pair to key on, so
// transfer files are named "<key>.scm-<seq>.tmp" beside the
// proxy files both processes share.  Same contract as above.
int broker_prepare_key(const char *key, const int *fds, int count,
                       bool send_cred, char **token_out);
void broker_rollback(char *token); // deletes the transfer file, frees token
// 1 = batch claimed into *out, 0 = none pending, -errno on failure
// (a claimed-but-unmaterialisable batch is discarded and reported
// through the return so recvmsg can set MSG_CTRUNC).
int broker_claim(int fd, BrokerBatch *out);
int broker_claim_key(const char *key, BrokerBatch *out);
// True when a transfer file for this socket pair is waiting.
bool broker_pending(int fd);

} // namespace complete
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_COMPLETE_H
