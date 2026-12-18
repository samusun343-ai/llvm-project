# POSIX Partial-gap closure (WinCE OS layer)

Classification follows the project rule: same meaning -> native
API, similar but different -> compatibility correction,
fundamentally different -> separate specification, no
counterpart -> an alternative; `Unsupported`/`ENOSYS` is never
the final state, and a different-meaning value is never
returned as if correct.  New code is separated into
`partial.cpp` (ext object), `partial_lock.cpp` and
`partial_link.cpp` (always-linked util object); existing files
only delegate or carry weak hooks, so programs that use none
of this pull in neither ext nor ws2.  State that must cross a
spawn (identity, rlimits, affinity, prctl name) rides in a
trailing `WSP2` descriptor blob; older readers ignore it.

| Item | Class | Implementation | Remaining limit |
|---|---|---|---|
| exec family (`execl/execlp/execvpe/execveat/fexecve` added) | Emulated | spawn+wait+`_exit(status)`; all inheritable fds inherited, `O_CLOEXEC` honoured; virtual pid/ppid/pgid/sid, identity, rlimits, affinity carried in descriptor | Native process is new (parent waits on the spawn); EXT fds (epoll/timerfd/...) close in the child; signal dispositions reset only as far as the signal layer models |
| `SCM_CREDENTIALS` | Emulated | Sender virtual euid/egid + synthetic pid recorded in the ancillary batch and delivered; forged uid/gid rejected | Same-process ancillary queue only, as before |
| `setuid` family | Emulated | Full r/e/s uid/gid + supplementary-groups state machine, privilege rules, inherited across spawn, reflected in `chown` checks, `statx`, auxv, credentials | Single device user underneath; no file ownership on the filesystem |
| `uname` | Emulated | Device facts only (Windows CE, hostname via ws2 when linked, 6.0, armv5tej) | Release/version are the OS family version, not a measured build number |
| `rlimit`/`prlimit` | Emulated + enforced | Linux numbering 0-15, hard-limit rules; enforced at fd allocation (`NOFILE`/`EMFILE`), file write (`FSIZE`/`SIGXFSZ`+`EFBIG`), spawn (`NPROC`/`EAGAIN`), `mlock` (`MEMLOCK`); `prlimit` self only, known child `EPERM`, unknown `ESRCH` | Limits without a gate in this layer (CPU, DATA, STACK, ...) are recorded and reported, not enforced |
| `rusage`/`times` | Emulated, measured | Monotonic elapsed, fd read/write byte counters -> inblock/oublock, VirtualQuery resident sampling -> maxrss high-water, reaped-child lifetime accumulation, signal/context-switch counters | No user/kernel split exists to measure: all time is utime, stime is 0, stated |
| affinity / `gettid` | Emulated | Mask stored and inherited; mask without cpu0 is `EINVAL` on the single core; other pid: known child `EPERM`, unknown `ESRCH`; tid is a stable positive hash of the thread descriptor | One CPU; tid is synthetic, not a kernel tid |
| `sigwait` family + `sigaltstack` | Emulated | `sigqueue` values/sender/code kept in a 64-entry queue and delivered through `sigwaitinfo`/`sigtimedwait`/`SA_SIGINFO`; SIGCHLD carries status; `SA_ONSTACK` handlers really run on the alternate stack (ARM sp switch in `signal_state.cpp`) | Cross-process `sigqueue` value is lost (only the signal crosses); alt-stack switch is ARM-only, other arches run on the normal stack |
| `readlinkat` | Native/Emulated | Marker symlinks natively; `/proc/self/exe`, `/proc/self/cwd`, `/proc/self/fd/N`, `/dev/fd/N` (socket/pipe as `socket:[ino]`), `AT_EMPTY_PATH`; ENOENT vs EINVAL distinguished | `/proc` is the emulated view, only these paths |
| `fallocate` / `posix_fadvise` | Emulated | All modes: keep-size, punch-hole, collapse/insert range (chunked shift), zero-range, unshare, no-hide-stale; FSIZE gate. Fadvise validates advice, records it, `WILLNEED` really readaheads | No sparse/hole reporting underneath; cache advice other than readahead cannot drop device cache and does not pretend to |
| `getauxval` / `prctl` | Emulated | `AT_RANDOM` is 16 real CSPRNG bytes at a stable address; UID/EUID/GID/EGID from virtual identity; prctl name (also pthread name), dumpable, keepcaps, no-new-privs, seccomp query, pdeathsig recorded, timerslack, tid-address, capbset | `AT_PHDR`-class entries are 0 (no such image layout); seccomp filter is recorded, not enforced; kernel does not clear the tid cell on exit |
| `getifaddrs` / `if_nameindex` | Emulated | Loopback plus every IPv4 address the ws2 resolver reports for the device hostname, deduped, `eth0...`; `if_nameindex/if_freenameindex` added; multi-entry list building fixed | Netmask/broadcast are not knowable through the verified ws2 surface: reported as /32 host route with broadcast = address, stated, not an invented subnet. IPv6 interfaces not enumerated |
| `pthread_cancel` async | Emulated (Partial) | Async cancel interrupts every wait in the thread layer within 10 ms (mutex/cond/rwlock/join/spin; cond reacquires its mutex first), self-cancel and type/state changes deliver immediately | A pure busy loop with no wait or cancellation point cannot be interrupted: no verified SuspendThread/GetThreadContext in the coredll import set, and none was invented |
| `daemon` | Emulated | Spawn-helper separation: same exe re-run detached in a new session with a helper marker; helper applies chdir/setsid/stdio->/dev/null and returns from `daemon()`; parent exits 0; fds >= 3 inherited, `noclose` inherits all | Code before `daemon()` runs twice (call it before non-repeatable side effects); original argv only when the crt recorded it, else argv[0] |
| `flock` / `lockf` | Emulated | Cross-process advisory registry in temp, named-mutex serialised, heartbeat + 5 s stale expiry; SH/EX/UN/NB, conversion, `lockf` F_ULOCK/F_LOCK/F_TLOCK/F_TEST, record locks and F_GETLK conflict reporting share it | A process stopped > 5 s loses its locks to stale expiry; non-libc processes do not participate; path identity is a case-folded hash (collision only over-serialises) |
| symlink/hardlink nlink + dangling | Emulated | Sidecar link index per target: nlink maintained for stat/statx, hardlink survives unlink/rename of the original name via a backing file, symlink rename leaves the link pointing at the old name (correct), sidecars hidden from directory listings | Marker/sidecar files are visible to foreign processes; index is per-directory metadata, not filesystem links |
| `mlock2` + residency watch | Conditional | Range registry (128), `RLIMIT_MEMLOCK` enforced, pages touched, 250 ms watchdog re-touches and tracks residency, `MLOCK_ONFAULT` deferred, munlock splits ranges, `mlockall` registers heap/stack allocations, `mincore` from VirtualQuery commit state | No paging file exists, so the contract is residency, not pinning against a pager; loss is observable through `mincore` |
| `system`/`popen` shell | Emulated | Glob (`* ? [class]`, dotfile rule, sorted, no-match literal, component-wise), command substitution `$(...)`/backquotes (temp-file capture, trailing newlines stripped), subshells `(...)` with isolated cwd/vars (threaded inside pipelines), background `&` with `$!`, `wait`/`jobs` builtins, here-documents `<<EOF`/`<<-EOF`/quoted delimiter | No job control, functions, aliases or arithmetic expansion; subshell fd-2 redirection not applied; `system()` joins background jobs before returning so no thread outlives the shell state |

Not verified: this change was not built, CI'd or QEMU-run
(task constraint).  Only static checks (registration
consistency, declaration/definition presence, balance) were
run in the sandbox.
