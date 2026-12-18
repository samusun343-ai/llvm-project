//===-- WinCE fork/vfork/clone (broker child) ---------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Item 1 of posix2.h.  No address-space duplication exists, so
// fork() spawns this same executable as a broker child:
//
//   * State inheritance is real: cwd, environment, pgid/sid and
//     every inheritable fd (files by path+offset, sockets/pipes by
//     proxy, directories by path; EXT objects cannot cross and are
//     closed in the child, as with posix_spawn) travel through the
//     spawn descriptor.  The child has its own synthetic pid, is in
//     the parent's process group/session, and waitpid/kill/job
//     control address it exactly like a spawned child.
//   * The broker never reaches main: proc_apply_spawn_descriptor
//     calls __wince_posix2_broker_check, which sees the
//     WINCE_FORK_BROKER environment entry and runs the broker loop
//     instead.  It serves a control directory:
//       cmd   parent -> broker, one command (line protocol below)
//       resp  broker -> parent, "<errno>\n"
//       done  written just before exec/exit (vfork release)
//     Commands: exec / exit / chdir / setpgid / setsid / dup2 /
//     close / call.  Arguments are one per line; an argument
//     containing a newline cannot cross (stated limit).
//   * The fork+exec idiom completes for real through
//     wince_fork_broker_exec() (posix2.h broker_exec), and plain
//     fork()+waitpid()/kill() behave as POSIX.  What cannot be
//     reproduced is resuming in the child at the fork() return
//     with a copy of memory: `if (pid == 0) { ... }` code does not
//     run in the broker.  Programs that need child-side work drive
//     the broker or use posix_spawn/clone.
//   * vfork() is the same broker child and does NOT block the
//     parent: the broker cannot exec/exit on its own (the child
//     branch never runs), so blocking the parent until exec/exit
//     deadlocks the only thread that can drive the broker with
//     wince_fork_broker_exec/exit (measured: vfork helper hung
//     until the probe's timeout kill).  Parent suspension until
//     exec/exit is therefore a stated Partial limit; the
//     synchronisation that exists is broker_exec/exit + waitpid.
//   * clone(CLONE_VM|CLONE_THREAD) is a real thread.  clone()
//     without CLONE_VM is a broker child that calls fn(arg) by
//     address: the broker is the same executable image, so the
//     function address is valid there; arg is passed by value, so
//     it must not point into parent heap/stack that the child does
//     not have (static/initialised data and integer args work).
//     CLONE_NEW* flags route through unshare() in the broker.

#include "src/__support/OSUtil/wince/posix2_internal.h"

#include "src/__support/OSUtil/wince/ext.h"
#include "src/__support/OSUtil/wince/process.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace posix2 {
namespace {

using namespace internal;

struct Broker {
  int32_t pid = 0;
  char *dir = nullptr;
};
Broker brokers[64];
volatile int32_t broker_counter = 0;

Broker *find_broker(int32_t pid) {
  for (auto &broker : brokers)
    if (broker.pid == pid)
      return &broker;
  return nullptr;
}

char *broker_file(const char *dir, const char *name) {
  return str_cat3(dir, "/", name);
}

int broker_command(Broker *broker, const char *cmd, size_t cmd_len) {
  char *resp_path = broker_file(broker->dir, "resp");
  char *cmd_path = broker_file(broker->dir, "cmd");
  if (resp_path == nullptr || cmd_path == nullptr) {
    heap_free(resp_path);
    heap_free(cmd_path);
    return ENOMEM;
  }
  int error = 0;
  char *resolved = resolve_path(resp_path, &error);
  if (resolved != nullptr) {
    unlink_resolved(resolved);
    heap_free(resolved);
  }
  int rc = write_file(cmd_path, cmd, cmd_len, false);
  heap_free(cmd_path);
  if (rc != 0) {
    heap_free(resp_path);
    return rc;
  }
  rc = ETIMEDOUT;
  for (int i = 0; i < 5000; ++i) {
    unsigned char *data = nullptr;
    size_t len = 0;
    if (read_file(resp_path, &data, &len) == 0 && len > 0) {
      int64_t value = EIO;
      parse_i64(reinterpret_cast<const char *>(data), &value);
      rc = static_cast<int>(value);
      heap_free(data);
      break;
    }
    heap_free(data);
    // Broker died without answering (killed/crashed): report
    // ESRCH at once.  proc_kill(pid, 0) cannot detect this -- it
    // succeeds for an unreaped zombie by design -- so poll the
    // exited state directly; the wait status stays for the
    // caller's waitpid.
    if (proc_child_exited(broker->pid)) {
      rc = ESRCH;
      break;
    }
    ::Sleep(2);
  }
  heap_free(resp_path);
  return rc;
}

// Build a line-protocol command: op, then each argument on its
// own line.  Caller frees.
char *build_command(const char *op, const char *const *args, int nargs,
                    size_t *len_out) {
  size_t cap = str_len(op) + 2;
  for (int i = 0; i < nargs; ++i)
    cap += str_len(args[i]) + 1;
  auto *cmd = static_cast<char *>(heap_alloc(cap));
  if (cmd == nullptr)
    return nullptr;
  size_t len = 0;
  auto append = [&](const char *text) {
    size_t n = str_len(text);
    mem_copy(cmd + len, text, n);
    len += n;
    cmd[len++] = '\n';
  };
  append(op);
  for (int i = 0; i < nargs; ++i)
    append(args[i]);
  cmd[len] = '\0';
  *len_out = len;
  return cmd;
}

int simple_command(int32_t pid, const char *op, const char *const *args,
                   int nargs) {
  Broker *broker = find_broker(pid);
  if (broker == nullptr)
    return ESRCH;
  size_t len = 0;
  char *cmd = build_command(op, args, nargs, &len);
  if (cmd == nullptr)
    return ENOMEM;
  int rc = broker_command(broker, cmd, len);
  heap_free(cmd);
  return rc;
}

} // namespace

int fork_impl(int32_t *pid_out, bool vfork_semantics) {
  checkpoint_syscall(2 /*fork*/, 0, 0, 0);
  int error = 0;
  const char *exe = proc_executable_path(&error);
  if (exe == nullptr)
    return error != 0 ? error : EIO;

  // Control directory.
  int32_t n = ::InterlockedIncrement(&broker_counter);
  char leaf[96] = "broker-";
  size_t len = append_i32(leaf, 7, proc_self_pid());
  leaf[len++] = '-';
  leaf[len] = '\0';
  append_i32(leaf, len, n);
  char *dir = temp_file_path(leaf);
  if (dir == nullptr)
    return ENOMEM;
  mkdir_at(AT_FDCWD_VALUE, dir);

  // Environment: inherit, plus the broker marker (replacing any
  // marker we ourselves were spawned with, so nested fork works).
  int env_count = 0;
  if (environ != nullptr)
    while (environ[env_count] != nullptr)
      ++env_count;
  auto **envp = static_cast<char **>(
      heap_alloc(sizeof(char *) * (env_count + 2)));
  char *marker = str_cat3("WINCE_FORK_BROKER=", dir, "");
  if (envp == nullptr || marker == nullptr) {
    heap_free(envp);
    heap_free(marker);
    heap_free(dir);
    return ENOMEM;
  }
  int out = 0;
  for (int i = 0; i < env_count; ++i)
    if (!str_prefix(environ[i], "WINCE_FORK_BROKER="))
      envp[out++] = environ[i];
  envp[out++] = marker;
  envp[out] = nullptr;

  // Inherit every fd that can cross (EXT objects cannot).
  SpawnFileActions actions{};
  spawn_actions_init(&actions);
  for (int fd = 0; fd < MAX_FDS; ++fd)
    if (fd_is_open(fd) && fd_kind(fd) != FdKind::EXT)
      spawn_actions_adddup2(&actions, fd, fd);

  char *argv[2] = {const_cast<char *>(exe), nullptr};
  int32_t pid = 0;
  int rc = proc_spawn(&pid, exe, &actions, nullptr, argv, envp, false);
  spawn_actions_destroy(&actions);
  heap_free(envp);
  heap_free(marker);
  if (rc != 0) {
    heap_free(dir);
    return rc;
  }
  Broker *slot = nullptr;
  for (auto &broker : brokers)
    if (broker.pid == 0) {
      slot = &broker;
      break;
    }
  if (slot == nullptr) {
    proc_kill(pid, 9);
    heap_free(dir);
    return EAGAIN;
  }
  slot->pid = pid;
  slot->dir = dir;
  *pid_out = pid;

  // vfork_semantics deliberately does not block here (see the
  // file header): "done" is only written when the broker serves
  // an exec/call/exit command, and commands are issued by the
  // parent thread this call would be blocking, so waiting for
  // "done" is a self-deadlock, not the vfork contract.  The
  // broker still writes "done" on exec/call/exit for any future
  // observer; vfork's parent suspension is the stated Partial
  // limit of the broker model.
  (void)vfork_semantics;
  return 0;
}

int broker_exec(int32_t pid, const char *path, char *const *argv,
                char *const *envp) {
  Broker *broker = find_broker(pid);
  if (broker == nullptr || path == nullptr || argv == nullptr)
    return broker == nullptr ? ESRCH : EINVAL;
  int argc = 0;
  while (argv[argc] != nullptr)
    ++argc;
  int envc = 0;
  if (envp != nullptr)
    while (envp[envc] != nullptr)
      ++envc;
  // exec\n<path>\n<argc>\n<argv...>\n<envc>\n<env...>\n
  size_t cap = 64 + str_len(path);
  for (int i = 0; i < argc; ++i)
    cap += str_len(argv[i]) + 1;
  for (int i = 0; i < envc; ++i)
    cap += str_len(envp[i]) + 1;
  auto *cmd = static_cast<char *>(heap_alloc(cap));
  if (cmd == nullptr)
    return ENOMEM;
  size_t len = 0;
  auto append = [&](const char *text) {
    size_t n = str_len(text);
    mem_copy(cmd + len, text, n);
    len += n;
    cmd[len++] = '\n';
  };
  char number[24];
  append("exec");
  append(path);
  append_i32(number, 0, argc);
  append(number);
  for (int i = 0; i < argc; ++i)
    append(argv[i]);
  append_i32(number, 0, envc);
  append(number);
  for (int i = 0; i < envc; ++i)
    append(envp[i]);
  cmd[len] = '\0';
  int rc = broker_command(broker, cmd, len);
  heap_free(cmd);
  return rc;
}

int broker_exit(int32_t pid, int code) {
  char number[24];
  append_i32(number, 0, code);
  const char *args[] = {number};
  return simple_command(pid, "exit", args, 1);
}
int broker_chdir(int32_t pid, const char *path) {
  const char *args[] = {path};
  return simple_command(pid, "chdir", args, 1);
}
int broker_setpgid(int32_t pid, int32_t pgid) {
  char number[24];
  append_i32(number, 0, pgid);
  const char *args[] = {number};
  return simple_command(pid, "setpgid", args, 1);
}
int broker_dup2(int32_t pid, int oldfd, int newfd) {
  char a[24], b[24];
  append_i32(a, 0, oldfd);
  append_i32(b, 0, newfd);
  const char *args[] = {a, b};
  return simple_command(pid, "dup2", args, 2);
}
int broker_close(int32_t pid, int fd) {
  char a[24];
  append_i32(a, 0, fd);
  const char *args[] = {a};
  return simple_command(pid, "close", args, 1);
}

// --- clone ---------------------------------------------------------------------

namespace {
struct CloneThread {
  int (*fn)(void *);
  void *arg;
  int32_t *child_tid;
  bool clear_tid;
};
DWORD clone_thread_main(void *param) {
  auto *clone = static_cast<CloneThread *>(param);
  int rc = clone->fn(clone->arg);
  if (clone->clear_tid && clone->child_tid != nullptr)
    *clone->child_tid = 0;
  heap_free(clone);
  return static_cast<DWORD>(rc);
}
} // namespace

int clone_impl(int (*fn)(void *), void *arg, int flags, void *stack,
               int32_t *pid_out, int32_t *parent_tid, int32_t *child_tid,
               void *tls) {
  checkpoint_syscall(120 /*clone*/, static_cast<uint64_t>(flags), 0, 0);
  (void)tls; // CLONE_SETTLS: emutls is per-thread already; the
             // supplied TLS block layout is not ours to install.
  constexpr int CLONE_VM = 0x00000100;
  constexpr int CLONE_THREAD = 0x00010000;
  constexpr int CLONE_PARENT_SETTID = 0x00100000;
  constexpr int CLONE_CHILD_SETTID = 0x01000000;
  constexpr int CLONE_CHILD_CLEARTID = 0x00200000;
  constexpr int CLONE_NEWNS = 0x00020000;
  constexpr int CLONE_NEWUTS = 0x04000000;
  constexpr int CLONE_NEWIPC = 0x08000000;
  constexpr int CLONE_NEWUSER = 0x10000000;
  constexpr int CLONE_NEWPID = 0x20000000;
  constexpr int CLONE_NEWNET = 0x40000000;
  constexpr int CLONE_NEWCGROUP = 0x02000000;
  if (fn == nullptr)
    return EINVAL;

  if ((flags & CLONE_VM) != 0 || (flags & CLONE_THREAD) != 0) {
    // Real thread.  A supplied stack is a size hint only: the
    // thread runs on its own CE stack (stated in sys/clone.h).
    auto *clone = static_cast<CloneThread *>(heap_alloc(sizeof(CloneThread)));
    if (clone == nullptr)
      return ENOMEM;
    clone->fn = fn;
    clone->arg = arg;
    clone->child_tid = child_tid;
    clone->clear_tid = (flags & CLONE_CHILD_CLEARTID) != 0;
    DWORD tid = 0;
    HANDLE handle = ::CreateThread(nullptr, 256 * 1024, clone_thread_main,
                                   clone, 0, &tid);
    if (handle == nullptr) {
      heap_free(clone);
      return EAGAIN;
    }
    ::CloseHandle(handle);
    (void)stack;
    if ((flags & CLONE_PARENT_SETTID) != 0 && parent_tid != nullptr)
      *parent_tid = static_cast<int32_t>(tid);
    if ((flags & CLONE_CHILD_SETTID) != 0 && child_tid != nullptr)
      *child_tid = static_cast<int32_t>(tid);
    *pid_out = static_cast<int32_t>(tid);
    return 0;
  }

  // Broker child calling fn(arg) by address (see file header).
  int32_t pid = 0;
  int rc = fork_impl(&pid, false);
  if (rc != 0)
    return rc;
  int ns_flags = flags & (CLONE_NEWNS | CLONE_NEWUTS | CLONE_NEWIPC |
                          CLONE_NEWUSER | CLONE_NEWPID | CLONE_NEWNET |
                          CLONE_NEWCGROUP);
  char fn_text[24], arg_text[24], ns_text[24];
  append_i64(fn_text, 0,
             static_cast<int64_t>(reinterpret_cast<uintptr_t>(fn)));
  append_i64(arg_text, 0,
             static_cast<int64_t>(reinterpret_cast<uintptr_t>(arg)));
  append_i32(ns_text, 0, ns_flags);
  const char *args[] = {fn_text, arg_text, ns_text};
  rc = simple_command(pid, "call", args, 3);
  if (rc != 0) {
    proc_kill(pid, 9);
    return rc;
  }
  if ((flags & CLONE_PARENT_SETTID) != 0 && parent_tid != nullptr)
    *parent_tid = pid;
  *pid_out = pid;
  return 0;
}

// --- broker child side -----------------------------------------------------------

namespace {

// Split cmd into lines in place; returns line count (max 512).
int split_lines(char *cmd, char **lines, int max_lines) {
  int count = 0;
  char *p = cmd;
  while (*p != '\0' && count < max_lines) {
    lines[count++] = p;
    while (*p != '\0' && *p != '\n')
      ++p;
    if (*p == '\n')
      *p++ = '\0';
  }
  return count;
}

[[noreturn]] void broker_loop(const char *dir) {
  checkpoint(); // agent: job control + ptrace reach the broker
  char *cmd_path = broker_file(dir, "cmd");
  char *resp_path = broker_file(dir, "resp");
  char *done_path = broker_file(dir, "done");
  for (;;) {
    checkpoint();
    unsigned char *data = nullptr;
    size_t len = 0;
    if (cmd_path == nullptr || read_file(cmd_path, &data, &len) != 0 ||
        len == 0) {
      heap_free(data);
      ::Sleep(2);
      continue;
    }
    // Consume before executing: exec/exit never return here.
    int error = 0;
    char *resolved = resolve_path(cmd_path, &error);
    if (resolved != nullptr) {
      unlink_resolved(resolved);
      heap_free(resolved);
    }
    auto *cmd = static_cast<char *>(heap_alloc(len + 1));
    if (cmd == nullptr) {
      heap_free(data);
      continue;
    }
    mem_copy(cmd, data, len);
    cmd[len] = '\0';
    heap_free(data);
    char *lines[512];
    int nlines = split_lines(cmd, lines, 512);
    if (nlines == 0) {
      heap_free(cmd);
      continue;
    }
    const char *op = lines[0];
    int rc = 0;
    bool finish = false;
    int finish_code = 0;
    if (str_eq(op, "exit") && nlines >= 2) {
      int64_t code = 0;
      parse_i64(lines[1], &code);
      finish = true;
      finish_code = static_cast<int>(code);
    } else if (str_eq(op, "exec") && nlines >= 4) {
      // exec, path, argc, argv..., envc, env...
      int64_t argc = 0;
      parse_i64(lines[2], &argc);
      int envc_index = 3 + static_cast<int>(argc);
      int64_t envc = 0;
      if (envc_index < nlines)
        parse_i64(lines[envc_index], &envc);
      auto **argv = static_cast<char **>(
          heap_alloc(sizeof(char *) * static_cast<size_t>(argc + 1)));
      auto **envp = static_cast<char **>(
          heap_alloc(sizeof(char *) * static_cast<size_t>(envc + 1)));
      if (argv == nullptr || envp == nullptr) {
        rc = ENOMEM;
      } else {
        for (int64_t i = 0; i < argc; ++i)
          argv[i] = lines[3 + i];
        argv[argc] = nullptr;
        for (int64_t i = 0; i < envc; ++i)
          envp[i] = lines[envc_index + 1 + i];
        envp[envc] = nullptr;
        if (done_path != nullptr)
          write_file(done_path, "1\n", 2, false);
        if (resp_path != nullptr)
          write_file(resp_path, "0\n", 2, false);
        // execve_impl spawns, waits, and exits with the child's
        // status: the broker pid keeps the wait status the parent
        // expects from the fork child.
        rc = ext::execve_impl(lines[1], argv, envc > 0 ? envp : nullptr);
        finish = true;
        finish_code = 127;
      }
      heap_free(argv);
      heap_free(envp);
    } else if (str_eq(op, "call") && nlines >= 4) {
      int64_t fn_addr = 0, arg_value = 0, ns_flags = 0;
      parse_i64(lines[1], &fn_addr);
      parse_i64(lines[2], &arg_value);
      parse_i64(lines[3], &ns_flags);
      if (ns_flags != 0)
        unshare_impl(static_cast<int>(ns_flags));
      if (done_path != nullptr)
        write_file(done_path, "1\n", 2, false);
      if (resp_path != nullptr)
        write_file(resp_path, "0\n", 2, false);
      auto *fn = reinterpret_cast<int (*)(void *)>(
          static_cast<uintptr_t>(fn_addr));
      finish_code = fn(reinterpret_cast<void *>(
          static_cast<uintptr_t>(arg_value)));
      finish = true;
    } else if (str_eq(op, "chdir") && nlines >= 2) {
      rc = chdir_path(lines[1]);
    } else if (str_eq(op, "setpgid") && nlines >= 2) {
      int64_t pgid = 0;
      parse_i64(lines[1], &pgid);
      rc = proc_setpgid(0, static_cast<int32_t>(pgid));
    } else if (str_eq(op, "setsid")) {
      int32_t sid_error = 0;
      rc = proc_setsid(&sid_error) < 0 ? sid_error : 0;
    } else if (str_eq(op, "dup2") && nlines >= 3) {
      int64_t oldfd = 0, newfd = 0;
      parse_i64(lines[1], &oldfd);
      parse_i64(lines[2], &newfd);
      auto dup_or = fd_dup(static_cast<int>(oldfd), 0,
                           static_cast<int>(newfd));
      rc = dup_or.has_value() ? 0 : dup_or.error();
    } else if (str_eq(op, "close") && nlines >= 2) {
      int64_t fd = 0;
      parse_i64(lines[1], &fd);
      rc = fd_close(static_cast<int>(fd));
    } else {
      rc = EINVAL;
    }
    if (finish) {
      if (done_path != nullptr)
        write_file(done_path, "1\n", 2, false);
      if (resp_path != nullptr) {
        char text[24];
        size_t text_len = append_i32(text, 0, rc);
        text[text_len++] = '\n';
        text[text_len] = '\0';
        write_file(resp_path, text, text_len, false);
      }
      heap_free(cmd);
      fd_fini();
      __wince_exit_process(finish_code);
    }
    if (resp_path != nullptr) {
      char text[24];
      size_t text_len = append_i32(text, 0, rc);
      text[text_len++] = '\n';
      text[text_len] = '\0';
      write_file(resp_path, text, text_len, false);
    }
    heap_free(cmd);
  }
}

} // namespace

} // namespace posix2
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

extern "C" void __wince_posix2_broker_check(void) {
  using namespace LIBC_NAMESPACE::wince::posix2;
  const char *marker = getenv("WINCE_FORK_BROKER");
  if (marker == nullptr || marker[0] == '\0')
    return;
  // Copy the control directory BEFORE clearing the marker:
  // getenv returns a pointer into the environ entry, and the
  // descriptor applier installed that entry with setenv, so
  // overwriting it frees the old string and the replacement
  // allocation reuses the block -- the value's first byte (the
  // leading '/' of the directory) is overwritten with the new
  // entry's NUL, leaving dir == "" and the broker polling
  // "/cmd" forever while the parent times out (measured:
  // broker_exec ETIMEDOUT, vfork/clone helpers hung).
  char *dir = internal::str_dup(marker);
  if (dir == nullptr)
    return;
  // The marker must not leak into exec'd children as a broker
  // marker for them; broker_exec passes envp explicitly, and the
  // exec command's env replaces ours.  Clear it for our own
  // children (nested fork sets a fresh one).
  setenv("WINCE_FORK_BROKER", "", 1);
  broker_loop(dir);
}
