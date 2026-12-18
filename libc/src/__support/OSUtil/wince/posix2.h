//===-- WinCE POSIX completion layer (the former 11 gaps) ---------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Implementations for the eleven surfaces that used to end at
// ENOSYS, classified by closeness of meaning (design rule: almost
// same -> native, similar-but-different -> compatibility layer with
// the difference stated, fundamentally different -> separated
// specification, no counterpart -> an alternative mechanism, never
// ENOSYS as the final state).  Entrypoints in src/<area>/wince/ are
// thin wrappers over these functions; public types/macros live in
// wince-sysroot/ext-include/ (handwritten, since upstream llvm-libc
// has no yaml for most of these) except ptrace, whose yaml exists.
//
//  1. fork/vfork/clone   [Partial/Emulated, broker]  posix2_fork.cpp
//     No address-space duplication exists.  fork() spawns this same
//     executable as a broker child that inherits cwd/env/pgid/sid
//     and the inheritable fd set through the spawn descriptor, then
//     serves a control file: execve (the fork+exec idiom completes
//     for real), _exit, chdir, setpgid/setsid, dup2/close of the
//     inherited fds, and job-control stop/continue.  The parent
//     gets a real child pid it can waitpid/kill.  Limit, stated in
//     <unistd.h> users' terms: the child does NOT resume at the
//     fork() return with a copy of memory -- code in the
//     `if (pid == 0)` branch runs in the parent only if the program
//     drives the broker (wince_fork_broker_* below), otherwise the
//     broker waits for exec/_exit.  vfork() is the same broker
//     child without parent suspension: the broker cannot exec
//     or exit until the parent drives it, so blocking the parent
//     would deadlock that driving thread (measured hang); the
//     missing suspension is a stated Partial limit, and
//     broker_exec/exit + waitpid is the synchronisation.  clone() with CLONE_VM|CLONE_THREAD
//     is a real thread (Native); clone() without CLONE_VM is the
//     broker child running fn through the same control channel is
//     impossible (fn is a parent address), so it is broker+exec of
//     self is refused with EINVAL only for that flag combination --
//     see CHANGES.md.  CLONE_NEW* route to the namespace layer (7).
//  2. kqueue/kevent      [Emulated over epoll]      posix2_event.cpp
//     EVFILT_READ/WRITE over the epoll readiness engine, EVFILT_TIMER,
//     EVFILT_SIGNAL (consumable-signal poll), EVFILT_PROC (child
//     exit/stop), EVFILT_VNODE (stat polling, as inotify).  EV_ONESHOT/
//     EV_CLEAR/EV_DISPATCH honoured; NOTE_* flags per filter.
//  3. mq_*               [Emulated, file queue]     posix2_event.cpp
//     Priority queue persisted in a file under the temp directory
//     (named queues are cross-process; the file is the queue, a
//     named mutex serialises it), mq_notify via SIGEV_SIGNAL
//     (pending-set) / SIGEV_THREAD (thread) / SIGEV_NONE, timed
//     send/receive.  mqd_t is an EXT fd, so poll/epoll/kqueue see
//     readability.  Limit: message payloads are stored in the file,
//     so mq_msgsize is capped (see header) and a crashed holder can
//     leave a stale queue file until mq_unlink.
//  4. aio_*              [Emulated, thread pool]    posix2_event.cpp
//     aio_read/write/fsync over pread/pwrite on a bounded pool,
//     aio_error/aio_return/aio_cancel/aio_suspend, lio_listio
//     (LIO_WAIT/LIO_NOWAIT), SIGEV_SIGNAL/THREAD completion.
//  5. ptrace             [Partial, cooperative agent] posix2_debug.cpp
//     A tracee that links this layer runs a debug agent thread
//     (started by PTRACE_TRACEME or by the broker for fork children):
//     PEEK/POKE DATA/TEXT operate on the tracee's own memory through
//     the agent channel (control file), GETREGS reports the agent
//     checkpoint context, CONT/STEP/SYSCALL/KILL/DETACH drive the
//     cooperative stop points (libc checkpoints).  Limit: a foreign
//     process that never linked the agent cannot be attached
//     (ESRCH/EPERM, stated), and single-step is checkpoint-step, not
//     instruction-step -- there is no hardware debug exception path
//     reachable from user mode here.
//  6. mount/umount       [Emulated, path layer]     posix2_mount_ns.cpp
//     Virtual mount table consulted by resolve_path(): mounting a
//     directory (or a tmpfs/ramfs directory created under temp) over
//     a mountpoint redirects every path resolution under it, bind
//     mounts alias, MS_RDONLY is enforced at open, umount2 detaches.
//     Limit: only processes linking this layer see the table (it is
//     also written to a per-session file so spawned children inherit
//     it); foreign processes see the underlying tree.
//  7. unshare/setns      [Partial, descriptor]      posix2_mount_ns.cpp
//     Namespace descriptors are EXT fds carrying {type, id, root,
//     cwd, hostname, mount snapshot}.  CLONE_NEWNS snapshots the
//     mount table (later mounts are private), CLONE_NEWUTS gives a
//     private hostname, CLONE_NEWPID/NET/USER/IPC create isolated
//     registries for children spawned afterwards (pid numbering,
//     AF_UNIX rendezvous root, uid/gid view, mq/sem name root).
//     setns() joins a descriptor's view.  Limit: isolation is at
//     this layer's registries/path resolution, not kernel objects;
//     a foreign process is in none of them.
//  8. bpf                [Emulated, user-space VM]  posix2_bpf_uring.cpp
//     Classic BPF (sock_filter) interpreter + eBPF subset verifier/
//     interpreter (ALU64/32, LD/ST, jumps, helper calls 1..6 mapped
//     to map lookup/update/delete, ktime, trace printk to debug
//     out).  Maps (hash/array/percpu-array) are EXT fds with
//     lookup/update/delete/get_next_key; programs are EXT fds,
//     attachable as socket filters (SO_ATTACH_BPF through the
//     socket layer hook) and runnable via BPF_PROG_TEST_RUN.
//     Limit: no JIT, no kernel hooks (kprobe/tc/XDP attach records
//     the attachment and runs on the corresponding user-space event
//     where one exists, else the program simply never fires --
//     stated, not faked).
//  9. io_uring           [Emulated, ring + pool]    posix2_bpf_uring.cpp
//     User-space SQ/CQ rings in mmap'd memory with the real struct
//     layouts, io_uring_setup/enter/register; READ/WRITE/READV/
//     WRITEV/FSYNC/NOP/POLL_ADD/ACCEPT/CONNECT/SEND/RECV/TIMEOUT
//     executed by a worker pool + epoll readiness, IOSQE_IO_LINK
//     chains, fixed files/buffers registration.  Limit: submission
//     is copied out at enter (no kernel polling thread), SQPOLL is
//     a helper thread; ordering is per-chain, not device ordering.
// 10. seccomp/landlock/fanotify/perf_event
//                        [Partial, cooperative]     posix2_security.cpp
//     seccomp: classic-BPF filter over a synthesised seccomp_data
//     evaluated at this layer's entrypoint checkpoints (the calls
//     this libc makes on the program's behalf); SECCOMP_RET_KILL/
//     TRAP/ERRNO/LOG/ALLOW honoured there.  Limit: raw coredll
//     calls by the program itself bypass it -- stated.
//     landlock: ruleset EXT fd, path-beneath rules enforced in
//     resolve_path/open after restrict_self; no_new_privs via prctl
//     state.  fanotify: EXT fd, marks over stat polling (as
//     inotify) plus permission events answered through the fd
//     (FAN_ALLOW/DENY) for opens through this layer.  perf_event_open:
//     timer-sampling thread + software counters (cpu-clock, task-
//     clock, page-faults approximated from VirtualQuery walks,
//     context-switches from the scheduler checkpoint counter),
//     mmap ring buffer with PERF_RECORD_SAMPLE/MMAP/EXIT records.
//     Limit: no PMU; hardware event types return the software
//     counter of closest meaning or EINVAL for types with none.
// 11. job control        [Partial, cooperative]     posix2_debug.cpp
//     SIGSTOP/SIGTSTP/SIGTTIN/SIGTTOU to a registered child writes
//     its job-control file; a child linking this layer (broker
//     children always do) checkpoints, reports stopped, and waits
//     for SIGCONT.  waitpid(WUNTRACED/WCONTINUED) and waitid report
//     WIFSTOPPED/WIFCONTINUED for real.  tcsetpgrp/tcgetpgrp keep
//     the foreground group; SIGTSTP from raise() stops self the
//     same way.  Limit: a child that never checkpoints (tight loop
//     with no libc call) stops late; foreign children cannot stop.
//
// Everything returns 0 / a value on success or an errno value
// (fd-returning functions return -errno), matching ext.h.

#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_POSIX2_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_POSIX2_H

#include "src/__support/macros/config.h"

#include <stddef.h>
#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace posix2 {

// --- 1. fork / vfork / clone (broker) -----------------------------------
// pid_out receives the broker child's synthetic pid.
int fork_impl(int32_t *pid_out, bool vfork_semantics);
// Drive a broker child: these are the operations the child side
// executes on request.  exec replaces the broker image (the usual
// fork+exec path needs no driving: execve() in the parent after
// fork is detected only if the program calls broker_exec instead;
// see CHANGES.md for the exact contract).
int broker_exec(int32_t pid, const char *path, char *const *argv,
                char *const *envp);
int broker_exit(int32_t pid, int code);
int broker_chdir(int32_t pid, const char *path);
int broker_setpgid(int32_t pid, int32_t pgid);
int broker_dup2(int32_t pid, int oldfd, int newfd);
int broker_close(int32_t pid, int fd);
// clone: fn/arg/stack/flags are the Linux clone(2) contract.
// CLONE_VM|CLONE_THREAD -> thread; else broker child (fn cannot run
// in the child, see header note) unless CLONE_NEW* only.
int clone_impl(int (*fn)(void *), void *arg, int flags, void *stack,
               int32_t *pid_out, int32_t *parent_tid, int32_t *child_tid,
               void *tls);

// --- 2. kqueue ------------------------------------------------------------
struct KEvent {
  uintptr_t ident;
  int16_t filter;
  uint16_t flags;
  uint32_t fflags;
  intptr_t data;
  void *udata;
};
int kqueue_impl(); // fd or -errno
int kevent_impl(int kq, const KEvent *changelist, int nchanges,
                KEvent *eventlist, int nevents, int64_t timeout_ns,
                bool has_timeout, int *count);

// --- 3. mqueue --------------------------------------------------------------
struct MqAttr {
  long mq_flags;
  long mq_maxmsg;
  long mq_msgsize;
  long mq_curmsgs;
};
int mq_open_impl(const char *name, int oflag, uint32_t mode,
                 const MqAttr *attr); // fd or -errno
int mq_close_impl(int fd);
int mq_unlink_impl(const char *name);
int mq_send_impl(int fd, const char *msg, size_t len, unsigned prio,
                 int64_t deadline_ns /*0 = block forever, <0 = nowait*/);
int mq_receive_impl(int fd, char *msg, size_t len, unsigned *prio,
                    int64_t deadline_ns, size_t *done);
int mq_getattr_impl(int fd, MqAttr *attr);
int mq_setattr_impl(int fd, const MqAttr *newattr, MqAttr *oldattr);
// sigev: notification kind 0=none 1=signal(sig) 2=thread(fn,arg)
int mq_notify_impl(int fd, int kind, int sig, void (*fn)(void *), void *arg);

// --- 4. aio -----------------------------------------------------------------
// aiocb layout is the public one (ext-include/aio.h); the impl
// reads/writes it through these offsets so no public header is
// needed here.  aio_state is impl-private storage inside aiocb.
struct AioCbView {
  int fd;
  int lio_opcode;
  int reqprio;
  volatile void *buf;
  size_t nbytes;
  int64_t offset;
  int sigev_kind; // 0 none, 1 signal, 2 thread
  int sigev_sig;
  void (*sigev_fn)(void *);
  void *sigev_arg;
  void *state; // impl-owned, set by aio_*_impl
};
int aio_read_impl(AioCbView *cb);
int aio_write_impl(AioCbView *cb);
int aio_fsync_impl(int op, AioCbView *cb);
int aio_error_impl(AioCbView *cb);   // 0, EINPROGRESS, or errno
int aio_return_impl(AioCbView *cb, int64_t *result);
int aio_cancel_impl(int fd, AioCbView *cb); // AIO_CANCELED etc.
int aio_suspend_impl(AioCbView *const *list, int n,
                     int64_t timeout_ns /*relative, POSIX timespec*/,
                     bool has_timeout);
int lio_listio_impl(int mode, AioCbView *const *list, int n, int sigev_kind,
                    int sigev_sig, void (*sigev_fn)(void *), void *sigev_arg);

// --- 5. ptrace --------------------------------------------------------------
long ptrace_impl(int request, int32_t pid, void *addr, void *data,
                 int *error);

// --- 6. mount -----------------------------------------------------------------
int mount_impl(const char *source, const char *target,
               const char *fstype, unsigned long flags, const void *data);
int umount2_impl(const char *target, int flags);
// Path-layer hook: rewrite a resolved path through the mount table.
// Returns a heap copy (caller frees) or nullptr when no mount
// applies.  Weakly referenced from fd.cpp.
char *mount_rewrite(const char *resolved, int *readonly_out);

// --- 7. unshare / setns -------------------------------------------------------
int unshare_impl(int flags);
int setns_impl(int fd, int nstype);
int namespace_fd_impl(int nstype, int flags); // descriptor fd, -errno

// --- 8. bpf -------------------------------------------------------------------
int bpf_impl(int cmd, void *attr, unsigned size, int *error);
// Classic filter evaluation (seccomp + socket filters share it).
struct SockFilter {
  uint16_t code;
  uint8_t jt;
  uint8_t jf;
  uint32_t k;
};
uint32_t classic_bpf_run(const SockFilter *prog, unsigned len,
                         const unsigned char *data, size_t data_len);

// --- 9. io_uring --------------------------------------------------------------
int io_uring_setup_impl(unsigned entries, void *params /*128B public*/);
int io_uring_enter_impl(int fd, unsigned to_submit, unsigned min_complete,
                        unsigned flags, int *submitted);
int io_uring_register_impl(int fd, unsigned opcode, void *arg,
                           unsigned nr_args);

// --- 10. seccomp / landlock / fanotify / perf ---------------------------------
int seccomp_impl(unsigned operation, unsigned flags, void *args);
int landlock_create_ruleset_impl(const void *attr, size_t size,
                                 uint32_t flags); // fd or -errno
int landlock_add_rule_impl(int ruleset_fd, int rule_type, const void *attr,
                           uint32_t flags);
int landlock_restrict_self_impl(int ruleset_fd, uint32_t flags);
int fanotify_init_impl(unsigned flags, unsigned event_f_flags);
int fanotify_mark_impl(int fd, unsigned flags, uint64_t mask, int dirfd,
                       const char *path);
int perf_event_open_impl(void *attr /*public layout*/, int32_t pid, int cpu,
                         int group_fd, unsigned long flags);

// --- 11. job control ------------------------------------------------------------
// Called from proc_kill (weak hook) for SIGSTOP/SIGCONT family and
// from wait paths.  Returns 0 when handled, else an errno value;
// -1 means "not a job-control signal, fall through".
int job_signal(int32_t pid, int sig);
// Cooperative checkpoint: every posix2 entrypoint and the broker /
// agent loops call this; a pending stop parks the calling thread
// until SIGCONT.  Also the seccomp/ptrace checkpoint.
void checkpoint();
// Wait-side: 1 = stopped event pending for pid, 2 = continued,
// 0 = none; consumes the event when consume=true.
int job_event(int32_t pid, int *sig_out, bool consume);

} // namespace posix2
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_POSIX2_H
