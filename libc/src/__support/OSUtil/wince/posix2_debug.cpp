//===-- WinCE job control + ptrace (cooperative agent) ------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Items 5 and 11 of posix2.h.  There is no asynchronous delivery and
// no debug exception path reachable from user mode, so both are
// cooperative: a process linking this layer runs an agent thread
// (spawned children start it from the descriptor applier, broker
// children are agents by construction, other processes start it on
// first checkpoint/stop).  Parent and child rendezvous through a
// per-pid control directory under the temp directory:
//
//   <temp>/.wince-job-<pid>/alive     agent present (attachable)
//   <temp>/.wince-job-<pid>/req_stop  parent -> child: stop, sig
//   <temp>/.wince-job-<pid>/req_cont  parent -> child: continue
//   <temp>/.wince-job-<pid>/state     child -> parent:
//                                     "stopped <sig> <reported>" /
//                                     "continued 0 <reported>"
//   <temp>/.wince-job-<pid>/sigq      queued cooperative signals
//   <temp>/.wince-job-<pid>/pt_cmd    ptrace request (text)
//   <temp>/.wince-job-<pid>/pt_resp   ptrace response (text)
//
// A stop parks every thread that reaches checkpoint() (all posix2
// entrypoints, the broker loop, raise(SIGSTOP) itself) until
// SIGCONT; a thread in a tight loop with no libc call stops late.
// That is the stated limit, not a silent one.  ptrace PEEK/POKE run
// in the tracee through the agent, so they see real tracee memory;
// GETREGS reports the last checkpoint context (sp/lr/pc), other
// registers zero -- checkpoint-step, not instruction-step.

#include "src/__support/OSUtil/wince/posix2_internal.h"

#include "src/__support/OSUtil/wince/process.h"

extern "C" __attribute__((weak)) int __wince_posix2_seccomp_check(
    int nr, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
    uint64_t a5);

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace posix2 {
namespace {

using namespace internal;

[[maybe_unused]] constexpr int SIGCONT_V = 18;
[[maybe_unused]] constexpr int SIGSTOP_V = 19;
[[maybe_unused]] constexpr int SIGTSTP_V = 20;
[[maybe_unused]] constexpr int SIGTTIN_V = 21;
[[maybe_unused]] constexpr int SIGTTOU_V = 22;
[[maybe_unused]] constexpr int SIGTRAP_V = 5;
[[maybe_unused]] constexpr int SIGKILL_V = 9;

bool is_stop_sig(int sig) {
  return sig == SIGSTOP_V || sig == SIGTSTP_V || sig == SIGTTIN_V ||
         sig == SIGTTOU_V;
}

char *job_dir(int32_t pid) {
  char leaf[64] = "job-";
  append_i32(leaf, 4, pid);
  return temp_file_path(leaf);
}
char *job_file(int32_t pid, const char *name) {
  char *dir = job_dir(pid);
  if (dir == nullptr)
    return nullptr;
  char *out = str_cat3(dir, "/", name);
  heap_free(dir);
  return out;
}
int write_named(int32_t pid, const char *name, const char *text) {
  char *path = job_file(pid, name);
  if (path == nullptr)
    return ENOMEM;
  int rc = write_file(path, text, str_len(text), false);
  heap_free(path);
  return rc;
}
bool read_named(int32_t pid, const char *name, char *buf, size_t cap) {
  char *path = job_file(pid, name);
  if (path == nullptr)
    return false;
  unsigned char *data = nullptr;
  size_t len = 0;
  int rc = read_file(path, &data, &len);
  heap_free(path);
  if (rc != 0)
    return false;
  size_t n = len < cap - 1 ? len : cap - 1;
  mem_copy(buf, data, n);
  buf[n] = '\0';
  heap_free(data);
  return true;
}
void remove_named(int32_t pid, const char *name) {
  char *path = job_file(pid, name);
  if (path == nullptr)
    return;
  int error = 0;
  char *resolved = resolve_path(path, &error);
  if (resolved != nullptr) {
    unlink_resolved(resolved);
    heap_free(resolved);
  }
  heap_free(path);
}
bool named_exists(int32_t pid, const char *name) {
  char *path = job_file(pid, name);
  bool yes = path != nullptr && file_exists(path);
  heap_free(path);
  return yes;
}
void ensure_job_dir(int32_t pid) {
  char *dir = job_dir(pid);
  if (dir != nullptr) {
    mkdir_at(AT_FDCWD_VALUE, dir); // EEXIST is fine
    heap_free(dir);
  }
}

// --- agent (tracee / child side) -------------------------------------------
volatile int32_t agent_started = 0;
volatile int32_t stopped_flag = 0;
volatile int32_t stop_sig_state = 0;
volatile int32_t ptrace_mode = 0; // 1 = traced (TRACEME or ATTACH)
uintptr_t checkpoint_sp = 0;
uintptr_t checkpoint_pc = 0;
int32_t self_pid_cached = 0;

void write_state(const char *kind, int sig, int reported) {
  char text[64];
  size_t len = 0;
  for (size_t i = 0; kind[i] != '\0'; ++i)
    text[len++] = kind[i];
  text[len++] = ' ';
  text[len] = '\0';
  len = append_i32(text, len, sig);
  text[len++] = ' ';
  text[len] = '\0';
  len = append_i32(text, len, reported);
  text[len++] = '\n';
  text[len] = '\0';
  write_named(self_pid_cached, "state", text);
}

void enter_stopped(int sig) {
  stop_sig_state = sig;
  ::InterlockedExchange(&stopped_flag, 1);
  write_state("stopped", sig, 0);
}
void leave_stopped() {
  ::InterlockedExchange(&stopped_flag, 0);
  write_state("continued", 0, 0);
}

// Ptrace command execution in the tracee.  Text protocol, one
// command at a time; the tracer waits for pt_resp to appear.
void agent_ptrace_command(const char *cmd) {
  // "<op> <addr> <data>" decimal; op: peek poke getregs cont step kill detach
  char op[16] = {};
  size_t i = 0;
  while (cmd[i] != '\0' && cmd[i] != ' ' && i + 1 < sizeof(op)) {
    op[i] = cmd[i];
    ++i;
  }
  op[i] = '\0';
  int64_t addr = 0, data = 0;
  const char *rest = cmd + i;
  while (*rest == ' ')
    ++rest;
  parse_i64(rest, &addr);
  while (*rest != '\0' && *rest != ' ')
    ++rest;
  while (*rest == ' ')
    ++rest;
  parse_i64(rest, &data);

  char resp[256];
  size_t len = 0;
  resp[0] = '\0';
  if (str_eq(op, "peek")) {
    // Real tracee memory, validated so a bad address is EIO, not a wedge.
    if (!buffer_accessible(reinterpret_cast<const void *>(
                               static_cast<uintptr_t>(addr)),
                           sizeof(long), false)) {
      len = append_i32(resp, 0, -EIO);
    } else {
      long value = *reinterpret_cast<const long *>(
          static_cast<uintptr_t>(addr));
      len = append_i32(resp, 0, static_cast<int32_t>(value));
    }
  } else if (str_eq(op, "poke")) {
    if (!buffer_accessible(
            reinterpret_cast<void *>(static_cast<uintptr_t>(addr)),
            sizeof(long), true)) {
      len = append_i32(resp, 0, -EIO);
    } else {
      *reinterpret_cast<long *>(static_cast<uintptr_t>(addr)) =
          static_cast<long>(data);
      len = append_i32(resp, 0, 0);
    }
  } else if (str_eq(op, "getregs")) {
    // r0..r12, sp, lr, pc, cpsr: only the checkpoint context is
    // real; the rest are zero and documented as such.
    for (int r = 0; r < 17; ++r) {
      uint32_t value = 0;
      if (r == 13)
        value = static_cast<uint32_t>(checkpoint_sp);
      if (r == 14 || r == 15)
        value = static_cast<uint32_t>(checkpoint_pc);
      if (r > 0) {
        resp[len++] = ' ';
        resp[len] = '\0';
      }
      len = append_u32(resp, len, value);
    }
  } else if (str_eq(op, "cont") || str_eq(op, "step") ||
             str_eq(op, "syscall")) {
    // Step/syscall stop again at the next checkpoint.
    if (!str_eq(op, "cont"))
      write_named(self_pid_cached, "req_stop", "5\n"); // SIGTRAP
    remove_named(self_pid_cached, "req_cont");
    leave_stopped();
    len = append_i32(resp, 0, 0);
  } else if (str_eq(op, "detach")) {
    ptrace_mode = 0;
    leave_stopped();
    len = append_i32(resp, 0, 0);
  } else if (str_eq(op, "kill")) {
    len = append_i32(resp, 0, 0);
    write_named(self_pid_cached, "pt_resp", resp);
    __wince_exit_process(128 + SIGKILL_V);
  } else {
    len = append_i32(resp, 0, -EINVAL);
  }
  resp[len++] = '\n';
  resp[len] = '\0';
  write_named(self_pid_cached, "pt_resp", resp);
}

DWORD agent_thread(void *) {
  for (;;) {
    ::Sleep(5);
    int32_t pid = self_pid_cached;
    if (pid == 0)
      continue;
    // Cooperative signal queue: handlers run on this thread (the
    // same stated limit as the alarm thread in ext.cpp).
    char sigq[256];
    if (read_named(pid, "sigq", sigq, sizeof(sigq)) && sigq[0] != '\0') {
      remove_named(pid, "sigq");
      const char *p = sigq;
      while (*p != '\0') {
        int64_t sig = 0;
        if (parse_i64(p, &sig) && sig > 0 && sig < 32 &&
            !is_stop_sig(static_cast<int>(sig)) && sig != SIGCONT_V)
          raise(static_cast<int>(sig));
        while (*p != '\0' && *p != '\n')
          ++p;
        if (*p == '\n')
          ++p;
      }
    }
    if (stopped_flag == 0) {
      char req[32];
      if (read_named(pid, "req_stop", req, sizeof(req))) {
        remove_named(pid, "req_stop");
        int64_t sig = SIGSTOP_V;
        parse_i64(req, &sig);
        enter_stopped(static_cast<int>(sig));
      }
    } else {
      if (named_exists(pid, "req_cont")) {
        remove_named(pid, "req_cont");
        leave_stopped();
      }
      // While stopped (or traced), serve ptrace commands.
      char cmd[128];
      if (read_named(pid, "pt_cmd", cmd, sizeof(cmd)) && cmd[0] != '\0') {
        remove_named(pid, "pt_cmd");
        agent_ptrace_command(cmd);
      }
    }
    if (ptrace_mode != 0 && stopped_flag == 0) {
      char cmd[128];
      if (read_named(pid, "pt_cmd", cmd, sizeof(cmd)) && cmd[0] != '\0') {
        remove_named(pid, "pt_cmd");
        agent_ptrace_command(cmd);
      }
    }
  }
}

void ensure_agent() {
  if (agent_started != 0)
    return;
  if (::InterlockedCompareExchange(&agent_started, 1, 0) != 0)
    return;
  self_pid_cached = proc_self_pid();
  ensure_job_dir(self_pid_cached);
  write_named(self_pid_cached, "alive", "1\n");
  spawn_thread(agent_thread, nullptr, 64 * 1024);
}

} // namespace

void checkpoint() {
  int local = 0;
  checkpoint_sp = reinterpret_cast<uintptr_t>(&local);
  checkpoint_pc =
      reinterpret_cast<uintptr_t>(__builtin_return_address(0));
  ensure_agent();
  while (stopped_flag != 0)
    ::Sleep(5);
}

namespace internal {
void checkpoint_syscall(int nr, uint64_t a0, uint64_t a1, uint64_t a2) {
  checkpoint();
  if (__wince_posix2_seccomp_check != nullptr)
    __wince_posix2_seccomp_check(nr, a0, a1, a2, 0, 0, 0);
}
} // namespace internal

// --- parent side -------------------------------------------------------------

int job_signal(int32_t pid, int sig) {
  if (!is_stop_sig(sig) && sig != SIGCONT_V) {
    // Cooperative queue for other signals, agent children only.
    if (!named_exists(pid, "alive"))
      return -1;
    char *path = job_file(pid, "sigq");
    if (path == nullptr)
      return ENOMEM;
    char text[16];
    size_t len = append_i32(text, 0, sig);
    text[len++] = '\n';
    text[len] = '\0';
    int rc = write_file(path, text, len, true);
    heap_free(path);
    return rc;
  }
  if (!named_exists(pid, "alive"))
    return -1; // foreign child: caller keeps the honest ENOSYS
  ensure_job_dir(pid);
  if (sig == SIGCONT_V)
    return write_named(pid, "req_cont", "1\n");
  char text[16];
  size_t len = append_i32(text, 0, sig);
  text[len++] = '\n';
  text[len] = '\0';
  return write_named(pid, "req_stop", text);
}

int job_event(int32_t pid, int *sig_out, bool consume) {
  char state[64];
  if (!read_named(pid, "state", state, sizeof(state)))
    return 0;
  bool stopped = str_prefix(state, "stopped");
  bool continued = str_prefix(state, "continued");
  if (!stopped && !continued)
    return 0;
  // Parse "<kind> <sig> <reported>".
  const char *p = state;
  while (*p != '\0' && *p != ' ')
    ++p;
  while (*p == ' ')
    ++p;
  int64_t sig = 0;
  parse_i64(p, &sig);
  while (*p != '\0' && *p != ' ')
    ++p;
  while (*p == ' ')
    ++p;
  int64_t reported = 0;
  parse_i64(p, &reported);
  if (reported != 0)
    return 0;
  if (sig_out != nullptr)
    *sig_out = static_cast<int>(sig);
  if (consume) {
    char text[64];
    size_t len = 0;
    const char *kind = stopped ? "stopped" : "continued";
    for (size_t i = 0; kind[i] != '\0'; ++i)
      text[len++] = kind[i];
    text[len++] = ' ';
    text[len] = '\0';
    len = append_i32(text, len, static_cast<int32_t>(sig));
    text[len++] = ' ';
    text[len] = '\0';
    len = append_i32(text, len, 1);
    text[len++] = '\n';
    text[len] = '\0';
    write_named(pid, "state", text);
  }
  return stopped ? 1 : 2;
}

// --- ptrace (tracer side) ------------------------------------------------------
// Request numbers are the Linux ARM ones published in sys/ptrace.h.

namespace {
[[maybe_unused]] constexpr int PTRACE_TRACEME_V = 0;
[[maybe_unused]] constexpr int PTRACE_PEEKTEXT_V = 1;
[[maybe_unused]] constexpr int PTRACE_PEEKDATA_V = 2;
[[maybe_unused]] constexpr int PTRACE_PEEKUSER_V = 3;
[[maybe_unused]] constexpr int PTRACE_POKETEXT_V = 4;
[[maybe_unused]] constexpr int PTRACE_POKEDATA_V = 5;
[[maybe_unused]] constexpr int PTRACE_POKEUSER_V = 6;
[[maybe_unused]] constexpr int PTRACE_CONT_V = 7;
[[maybe_unused]] constexpr int PTRACE_KILL_V = 8;
[[maybe_unused]] constexpr int PTRACE_SINGLESTEP_V = 9;
[[maybe_unused]] constexpr int PTRACE_GETREGS_V = 12;
[[maybe_unused]] constexpr int PTRACE_SETREGS_V = 13;
[[maybe_unused]] constexpr int PTRACE_ATTACH_V = 16;
[[maybe_unused]] constexpr int PTRACE_DETACH_V = 17;
[[maybe_unused]] constexpr int PTRACE_SYSCALL_V = 24;
[[maybe_unused]] constexpr int PTRACE_SEIZE_V = 0x4206;
[[maybe_unused]] constexpr int PTRACE_INTERRUPT_V = 0x4207;

int ptrace_command(int32_t pid, const char *cmd, char *resp, size_t cap) {
  remove_named(pid, "pt_resp");
  int rc = write_named(pid, "pt_cmd", cmd);
  if (rc != 0)
    return rc;
  for (int i = 0; i < 2000; ++i) {
    if (read_named(pid, "pt_resp", resp, cap) && resp[0] != '\0') {
      remove_named(pid, "pt_resp");
      return 0;
    }
    ::Sleep(2);
  }
  return ETIMEDOUT;
}
} // namespace

long ptrace_impl(int request, int32_t pid, void *addr, void *data,
                 int *error) {
  checkpoint();
  *error = 0;
  if (request == PTRACE_TRACEME_V) {
    ensure_agent();
    ptrace_mode = 1;
    // POSIX: the tracee stops with SIGTRAP at the next exec; with
    // no exec boundary here it stops now, which is what a parent
    // doing fork+TRACEME+waitpid(WUNTRACED) observes either way.
    enter_stopped(SIGTRAP_V);
    return 0;
  }
  if (pid <= 0) {
    *error = ESRCH;
    return -1;
  }
  if (!named_exists(pid, "alive")) {
    *error = ESRCH; // foreign process: no agent, stated limit
    return -1;
  }
  char cmd[128];
  char resp[256];
  size_t len = 0;
  cmd[0] = '\0';
  auto append_cmd = [&](const char *word, int64_t a, int64_t d) {
    len = 0;
    for (size_t i = 0; word[i] != '\0'; ++i)
      cmd[len++] = word[i];
    cmd[len++] = ' ';
    cmd[len] = '\0';
    len = append_i64(cmd, len, a);
    cmd[len++] = ' ';
    cmd[len] = '\0';
    len = append_i64(cmd, len, d);
    cmd[len++] = '\n';
    cmd[len] = '\0';
  };
  switch (request) {
  case PTRACE_ATTACH_V:
  case PTRACE_SEIZE_V: {
    ensure_job_dir(pid);
    write_named(pid, "req_stop", "19\n");
    return 0;
  }
  case PTRACE_INTERRUPT_V:
    write_named(pid, "req_stop", "5\n");
    return 0;
  case PTRACE_PEEKTEXT_V:
  case PTRACE_PEEKDATA_V:
  case PTRACE_PEEKUSER_V: {
    // PEEKUSER offsets index the checkpoint register block; the
    // agent answers from its own memory for TEXT/DATA.  For USER
    // we translate through GETREGS below.
    if (request == PTRACE_PEEKUSER_V) {
      append_cmd("getregs", 0, 0);
      int rc = ptrace_command(pid, cmd, resp, sizeof(resp));
      if (rc != 0) {
        *error = rc;
        return -1;
      }
      long offset = reinterpret_cast<intptr_t>(addr);
      int index = static_cast<int>(offset / static_cast<long>(sizeof(long)));
      const char *p = resp;
      for (int i = 0; i < index; ++i) {
        while (*p != '\0' && *p != ' ')
          ++p;
        while (*p == ' ')
          ++p;
      }
      int64_t value = 0;
      if (!parse_i64(p, &value)) {
        *error = EIO;
        return -1;
      }
      return static_cast<long>(value);
    }
    append_cmd("peek", reinterpret_cast<intptr_t>(addr), 0);
    int rc = ptrace_command(pid, cmd, resp, sizeof(resp));
    if (rc != 0) {
      *error = rc;
      return -1;
    }
    int64_t value = 0;
    parse_i64(resp, &value);
    if (value < 0 && value >= -4095) {
      *error = static_cast<int>(-value);
      return -1;
    }
    return static_cast<long>(value);
  }
  case PTRACE_POKETEXT_V:
  case PTRACE_POKEDATA_V:
  case PTRACE_POKEUSER_V: {
    if (request == PTRACE_POKEUSER_V) {
      // Checkpoint registers are read-only observations; accepting
      // and discarding would pretend.  EIO is the honest answer.
      *error = EIO;
      return -1;
    }
    append_cmd("poke", reinterpret_cast<intptr_t>(addr),
               reinterpret_cast<intptr_t>(data));
    int rc = ptrace_command(pid, cmd, resp, sizeof(resp));
    if (rc != 0) {
      *error = rc;
      return -1;
    }
    int64_t value = 0;
    parse_i64(resp, &value);
    if (value < 0) {
      *error = static_cast<int>(-value);
      return -1;
    }
    return 0;
  }
  case PTRACE_GETREGS_V: {
    if (data == nullptr) {
      *error = EFAULT;
      return -1;
    }
    append_cmd("getregs", 0, 0);
    int rc = ptrace_command(pid, cmd, resp, sizeof(resp));
    if (rc != 0) {
      *error = rc;
      return -1;
    }
    auto *regs = static_cast<uint32_t *>(data);
    const char *p = resp;
    for (int i = 0; i < 17; ++i) {
      int64_t value = 0;
      parse_i64(p, &value);
      regs[i] = static_cast<uint32_t>(value);
      while (*p != '\0' && *p != ' ')
        ++p;
      while (*p == ' ')
        ++p;
    }
    return 0;
  }
  case PTRACE_SETREGS_V:
    *error = EIO; // see POKEUSER
    return -1;
  case PTRACE_CONT_V:
  case PTRACE_SINGLESTEP_V:
  case PTRACE_SYSCALL_V:
  case PTRACE_DETACH_V:
  case PTRACE_KILL_V: {
    const char *word = request == PTRACE_CONT_V        ? "cont"
                       : request == PTRACE_SINGLESTEP_V ? "step"
                       : request == PTRACE_SYSCALL_V    ? "syscall"
                       : request == PTRACE_DETACH_V     ? "detach"
                                                        : "kill";
    append_cmd(word, 0, 0);
    int rc = ptrace_command(pid, cmd, resp, sizeof(resp));
    if (rc != 0) {
      // A stopped tracee whose agent is parked in checkpoint still
      // serves commands; a timeout here means it exited.
      *error = rc;
      return -1;
    }
    return 0;
  }
  default:
    *error = EINVAL;
    return -1;
  }
}

} // namespace posix2
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

extern "C" {

int __wince_posix2_job_signal(int32_t pid, int sig) {
  return LIBC_NAMESPACE::wince::posix2::job_signal(pid, sig);
}
int __wince_posix2_job_event(int32_t pid, int *sig_out, int consume) {
  return LIBC_NAMESPACE::wince::posix2::job_event(pid, sig_out,
                                                  consume != 0);
}
void __wince_posix2_agent_start(void) {
  LIBC_NAMESPACE::wince::posix2::checkpoint();
}
void __wince_posix2_stop_self(int sig) {
  using namespace LIBC_NAMESPACE::wince::posix2;
  checkpoint(); // starts the agent
  // Park this thread until SIGCONT (agent clears the flag).
  // enter_stopped is file-local; go through the request file so
  // the state machine stays in one place.
  int32_t pid = LIBC_NAMESPACE::wince::proc_self_pid();
  __wince_posix2_job_signal(pid, sig);
  // Wait until the agent has registered the stop, then checkpoint
  // parks us.
  for (int i = 0; i < 200; ++i) {
    int seen = 0;
    if (__wince_posix2_job_event(pid, &seen, 0) == 1)
      break;
    ::Sleep(2);
  }
  checkpoint();
}

} // extern "C"
