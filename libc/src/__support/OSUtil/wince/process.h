//===-- WinCE child-process layer (posix_spawn/wait/kill) -------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Child processes over CreateProcessW, added for the Rust std
// full-support contract (design/rust-toolchain.md section 6,
// rust/std-full-report.md section 5).  WinCE has no fork, no
// process groups, no sessions, no asynchronous signal delivery and
// no environment block, so the mapping is:
//
//   posix_spawn[p]  CreateProcessW; ENOENT is returned directly
//                   when the program does not exist (std relies on
//                   this, as on tvOS/watchOS).  argv[1..] become the
//                   command line (Windows quoting, matching the
//                   crt argv splitter); the child's argv[0] is its
//                   module path, synthesised by crt0 as usual.
//   file actions    open/close/dup2/chdir are evaluated in the
//                   parent and handed to the child in a descriptor
//                   file named by a trailing command-line token
//                   (--wince-spawn-desc=<path>) that crt0 strips
//                   before main.  The child libc init applies it:
//                   cwd, environment (there is no OS env block to
//                   inherit through), and fd redirections.  A dup2
//                   of a regular file reopens the same path (with
//                   the parent's offset, or append mode); a dup2 of
//                   a socket/pipe fd is proxied over a loopback TCP
//                   connection the child connects back to, because
//                   handles cannot be inherited into the child's
//                   fd table.  Only our own toolchain's children
//                   apply the descriptor; spawning a foreign exe
//                   therefore shows it one extra argument.  The
//                   descriptor is written for every spawn, not
//                   only redirected ones: identity, inherited
//                   cwd and inherited environment are spawn
//                   semantics, and a child that skipped the
//                   descriptor reported pid/ppid 1 in "/" with
//                   an empty environment.
//   spawnattr       RESETIDS/USEVFORK/SETSIGDEF/SETSIGMASK are
//                   accepted (single user, fresh signal state, no
//                   async delivery).  SETPGROUP/SETSID are
//                   honoured through the descriptor: the child
//                   registry records pgid/sid, the descriptor
//                   tells the child, and killpg/waitpid(-pgid)
//                   address the group.  SETSCHEDPARAM/
//                   SETSCHEDULER and unknown flags fail honestly
//                   (ENOSYS/EINVAL).
//   waitpid         Real wait over the child registry: exit status
//                   is POSIX-encoded ((code & 0xff) << 8, or the
//                   terminating signal number after kill()).
//   kill/killpg     SIGKILL/SIGTERM to a registered child map to
//                   TerminateProcess; sig 0 is an existence check;
//                   other signals have no delivery mechanism and
//                   fail with ENOSYS.  kill(self) goes through
//                   raise() semantics.
//   getppid         The spawning parent's synthetic pid when this
//                   process was itself spawned through the
//                   descriptor, else 1 (the launcher).
//   getpid          This process's synthetic pid (below).
//   pgid/sid        Logical process groups/sessions kept in the
//                   compat layer: a launcher-started process is
//                   in the launcher's group/session (1), so
//                   setsid() is legal for it; children inherit
//                   unless SETPGROUP/SETSID says otherwise, and
//                   the descriptor carries the values so parent
//                   registry and child agree.  killpg and
//                   waitpid(-pgid) address the logical group.
//                   Groups are only visible inside the spawning
//                   subtree that registered them.
//
// Pids are synthetic: the device has no GetCurrentProcessId
// (verified against the generated coredll.def), so there is no
// native value to return.  Allocation goes through a
// device-wide registry (named mutex + counter file in the temp
// directory, from 1000 up, never reused while registered), so
// root processes and spawned children all hold distinct,
// lifetime-stable pids -- the observable pid semantics.  The
// value is not a kernel pid and means nothing to foreign
// processes.  PROCESS_INFORMATION's dwProcessId is not exposed:
// the child cannot learn it (no GetCurrentProcessId), so it
// cannot be the value getpid() reports.
//
// CreateProcessW is a direct ordinal import (@493 in
// wince-sysroot/coredll.def, declared in api.h) like every other
// entry point in this layer.
//
// Wrappers return errno values; they never set libc_errno, except
// proc_spawn/proc_waitpid/proc_kill which follow their public
// contracts as noted per function.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_PROCESS_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_PROCESS_H

#include "src/__support/macros/config.h"

#include <stddef.h>
#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {

// Opaque spawn attribute / file-action storage.  The sizes are the
// contract with the Rust libc crate (posix_spawnattr_t is
// [usize; 8], posix_spawn_file_actions_t is [usize; 4] on this
// 32-bit target) and with the public spawn.h type headers.
struct SpawnAttr {
  int16_t flags;
  int16_t reserved0;
  int32_t pgroup;
  uint32_t sigdefault[2]; // low words of the sigset (NSIG is 32)
  uint32_t sigmask[2];
  void *reserved1[2];
};
static_assert(sizeof(SpawnAttr) == 32, "posix_spawnattr_t contract size");

struct SpawnFileAction {
  int32_t type; // 1=open, 2=close, 3=dup2, 4=chdir
  int32_t fd;
  int32_t newfd;
  int32_t oflag;
  uint32_t mode;
  char *path; // owned copy for open/chdir, else nullptr
  SpawnFileAction *next;
};

struct SpawnFileActions {
  SpawnFileAction *head;
  SpawnFileAction *tail;
  uint32_t magic; // 'WSPA' once initialised
  uint32_t count;
};
static_assert(sizeof(SpawnFileActions) == 16,
              "posix_spawn_file_actions_t contract size");

// POSIX_SPAWN_* flag values (contract with the Rust libc crate;
// also published by the spawn.h macros header).
inline constexpr int SPAWN_RESETIDS = 1;
inline constexpr int SPAWN_SETPGROUP = 2;
inline constexpr int SPAWN_SETSIGDEF = 4;
inline constexpr int SPAWN_SETSIGMASK = 8;
inline constexpr int SPAWN_SETSCHEDPARAM = 16;
inline constexpr int SPAWN_SETSCHEDULER = 32;
inline constexpr int SPAWN_USEVFORK = 64;
inline constexpr int SPAWN_SETSID = 128;

// All of these return 0 or an errno value (the posix_spawn family
// contract: the error number is the return value, errno is not set).
int spawnattr_init(SpawnAttr *attr);
int spawnattr_destroy(SpawnAttr *attr);
int spawnattr_setflags(SpawnAttr *attr, int16_t flags);
int spawnattr_getflags(const SpawnAttr *attr, int16_t *flags);
int spawnattr_setpgroup(SpawnAttr *attr, int32_t pgroup);
int spawnattr_setsigdefault(SpawnAttr *attr, const void *sigset);
int spawnattr_setsigmask(SpawnAttr *attr, const void *sigset);

int spawn_actions_init(SpawnFileActions *actions);
int spawn_actions_destroy(SpawnFileActions *actions);
int spawn_actions_addopen(SpawnFileActions *actions, int fd, const char *path,
                          int oflag, uint32_t mode);
int spawn_actions_addclose(SpawnFileActions *actions, int fd);
int spawn_actions_adddup2(SpawnFileActions *actions, int fd, int newfd);
int spawn_actions_addchdir(SpawnFileActions *actions, const char *path);

// Spawn `path` (search_path=false) or search PATH/cwd/module dir
// for `path` (search_path=true, posix_spawnp).  Returns 0 and
// stores the synthetic child pid, or an errno value (ENOENT when
// the program does not exist).
// One-shot overrides for the next proc_spawn on this thread
// (exec keeps the virtual pid/ppid/pgid/sid; daemon detaches so
// the helper is not waitable by the parent).
struct SpawnOverride {
  int32_t child_pid = 0;
  int32_t parent_pid = 0;
  int32_t pgid = 0;
  int32_t sid = 0;
  bool use_child_pid = false;
  bool use_parent_pid = false;
  bool use_pgid_sid = false;
  bool detach = false;
};
void proc_set_next_spawn_override(const SpawnOverride *override);

int proc_spawn(int32_t *pid_out, const char *path,
               const SpawnFileActions *actions, const SpawnAttr *attr,
               char *const *argv, char *const *envp, bool search_path);

// waitpid: returns the reaped pid, 0 for WNOHANG with no exited
// child, or -1 with *error set to an errno value.  options is the
// public WNOHANG/WUNTRACED/WCONTINUED bitmask (stop/continue are
// accepted and never reported: there is no job control).
int32_t proc_waitpid(int32_t pid, int *status, int options, int *error);

// kill/killpg: 0 or an errno value.
int proc_kill(int32_t pid, int sig);
int proc_killpg(int32_t pgrp, int sig);

// Parent pid as described above; never fails.
int32_t proc_getppid();

// Own synthetic pid from the device-wide registry (allocated
// on first use for a launcher-started process, supplied by the
// descriptor for a spawned child).  getpid() reports this.
int32_t proc_self_pid();

// Process groups / sessions.  Own pgid/sid start as the
// launcher's (1) or the descriptor's; children inherit unless
// spawnattr says otherwise.  All return
// 0 (or the id) or an errno value as noted.
int32_t proc_getpgid(int32_t pid, int *error); // pid 0 = self
int32_t proc_getsid(int32_t pid, int *error);
int proc_setpgid(int32_t pid, int32_t pgid);   // 0 or errno
int32_t proc_setsid(int *error);               // new sid or -1
int32_t proc_self_pgid();
int32_t proc_self_sid();
// Number of registered children that have exited but not been
// reaped (SIGCHLD/signalfd/sigwait backing).
int proc_exited_child_count();
// True when pid is a registered child that has exited but not
// been reaped.  proc_kill(pid, 0) deliberately succeeds for such
// a zombie (POSIX existence), so it cannot answer "is the child
// still running"; liveness polls (fork broker) use this instead.
bool proc_child_exited(int32_t pid);

// Apply a spawn descriptor file (child side, called from
// __wince_libc_init before static initialisers run).  Best effort:
// a descriptor that cannot be read or applied leaves the defaults
// in place, because there is no way to report the failure to the
// parent after CreateProcess has succeeded.  The file is deleted.
void proc_apply_spawn_descriptor(const char *path);

// Module path of this process as a '/'-separated UTF-8 string
// (getexecname backing store), or nullptr with *error set.
const char *proc_executable_path(int *error);

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_PROCESS_H
