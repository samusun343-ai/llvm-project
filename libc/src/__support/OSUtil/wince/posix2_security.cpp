//===-- WinCE seccomp / landlock / fanotify / perf_event ----------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Item 10 of posix2.h.  All four are cooperative, enforced at this
// layer's checkpoints, and say so:
//
//   seccomp   classic-BPF over a synthesised seccomp_data,
//             evaluated in checkpoint_syscall() -- i.e. at the
//             entrypoints this libc implements for the program.
//             Raw coredll calls made by the program itself bypass
//             it; there is no kernel syscall boundary to filter.
//   landlock  ruleset fd + path-beneath rules enforced in
//             fd_open_flags through __wince_posix2_path_check,
//             together with read-only mount enforcement.
//   fanotify  marks over stat polling (as inotify) for notify
//             events; permission events (FAN_OPEN_PERM and
//             friends) are answered through the fd for opens that
//             go through this layer, with a bounded wait.
//   perf      timer-sampling thread + software counters and an
//             mmap ring of PERF_RECORD_* records.  No PMU exists
//             to read; hardware types map to the closest software
//             counter or fail EINVAL where there is none.

#include "src/__support/OSUtil/wince/posix2_internal.h"

#include "src/__support/OSUtil/wince/process.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace posix2 {
namespace {

using namespace internal;

uint32_t load_u32(const void *base, size_t offset) {
  uint32_t value;
  mem_copy(&value, static_cast<const unsigned char *>(base) + offset, 4);
  return value;
}
uint64_t load_u64(const void *base, size_t offset) {
  uint64_t value;
  mem_copy(&value, static_cast<const unsigned char *>(base) + offset, 8);
  return value;
}
void store_u32(void *base, size_t offset, uint32_t value) {
  mem_copy(static_cast<unsigned char *>(base) + offset, &value, 4);
}
void store_u64(void *base, size_t offset, uint64_t value) {
  mem_copy(static_cast<unsigned char *>(base) + offset, &value, 8);
}

// --- seccomp -------------------------------------------------------------------

struct SeccompFilter {
  SockFilter *prog = nullptr;
  unsigned len = 0;
  SeccompFilter *next = nullptr;
};
SeccompFilter *seccomp_filters = nullptr;
bool seccomp_strict = false;
bool no_new_privs_state = false;

[[maybe_unused]] constexpr uint32_t SECCOMP_RET_KILL_PROCESS_V = 0x80000000u;
[[maybe_unused]] constexpr uint32_t SECCOMP_RET_KILL_THREAD_V = 0x00000000u;
[[maybe_unused]] constexpr uint32_t SECCOMP_RET_TRAP_V = 0x00030000u;
[[maybe_unused]] constexpr uint32_t SECCOMP_RET_ERRNO_V = 0x00050000u;
[[maybe_unused]] constexpr uint32_t SECCOMP_RET_USER_NOTIF_V = 0x7fc00000u;
[[maybe_unused]] constexpr uint32_t SECCOMP_RET_TRACE_V = 0x7ff00000u;
[[maybe_unused]] constexpr uint32_t SECCOMP_RET_LOG_V = 0x7ffc0000u;
[[maybe_unused]] constexpr uint32_t SECCOMP_RET_ALLOW_V = 0x7fff0000u;

} // namespace

int seccomp_impl(unsigned operation, unsigned flags, void *args) {
  // SECCOMP_SET_MODE_STRICT=0, SET_MODE_FILTER=1,
  // GET_ACTION_AVAIL=2, GET_NOTIF_SIZES=3.
  if (operation == 0) {
    seccomp_strict = true;
    return 0;
  }
  if (operation == 2) {
    if (args == nullptr)
      return EFAULT;
    uint32_t action = load_u32(args, 0);
    switch (action & 0xffff0000u) {
    case SECCOMP_RET_KILL_PROCESS_V:
    case SECCOMP_RET_KILL_THREAD_V:
    case SECCOMP_RET_TRAP_V:
    case SECCOMP_RET_ERRNO_V:
    case SECCOMP_RET_LOG_V:
    case SECCOMP_RET_ALLOW_V:
      return 0;
    default:
      return EOPNOTSUPP;
    }
  }
  if (operation == 3) {
    if (args == nullptr)
      return EFAULT;
    store_u32(args, 0, 80); // seccomp_notif size (documented layout)
    store_u32(args, 4, 24); // seccomp_notif_resp
    store_u32(args, 8, 64); // seccomp_data
    return 0;
  }
  if (operation != 1)
    return EINVAL;
  // SET_MODE_FILTER: args is struct sock_fprog {unsigned short len;
  // struct sock_filter *filter;} -- on this 32-bit target the
  // pointer follows at offset 4.
  if (args == nullptr)
    return EFAULT;
  unsigned len = load_u32(args, 0) & 0xffff;
  const auto *prog =
      reinterpret_cast<const SockFilter *>(load_u32(args, 4));
  if (prog == nullptr || len == 0 || len > 4096)
    return EINVAL;
  constexpr unsigned SECCOMP_FILTER_FLAG_TSYNC_V = 1;
  constexpr unsigned SECCOMP_FILTER_FLAG_LOG_V = 2;
  constexpr unsigned SECCOMP_FILTER_FLAG_SPEC_ALLOW_V = 4;
  [[maybe_unused]] constexpr unsigned SECCOMP_FILTER_FLAG_NEW_LISTENER_V = 8;
  if ((flags & ~(SECCOMP_FILTER_FLAG_TSYNC_V | SECCOMP_FILTER_FLAG_LOG_V |
                 SECCOMP_FILTER_FLAG_SPEC_ALLOW_V)) != 0)
    return EINVAL; // NEW_LISTENER needs a supervisor fd: not faked
  auto *filter = static_cast<SeccompFilter *>(
      heap_alloc(sizeof(SeccompFilter)));
  if (filter == nullptr)
    return ENOMEM;
  *filter = SeccompFilter{};
  filter->prog = static_cast<SockFilter *>(heap_alloc(len * sizeof(SockFilter)));
  if (filter->prog == nullptr) {
    heap_free(filter);
    return ENOMEM;
  }
  mem_copy(filter->prog, prog, len * sizeof(SockFilter));
  filter->len = len;
  filter->next = seccomp_filters;
  seccomp_filters = filter;
  return 0;
}

namespace internal {
bool seccomp_no_new_privs() { return no_new_privs_state; }
void seccomp_set_no_new_privs() { no_new_privs_state = true; }
} // namespace internal

// --- landlock ------------------------------------------------------------------

namespace {

struct LandlockRule {
  char *path = nullptr; // resolved
  uint64_t allowed = 0;
  LandlockRule *next = nullptr;
};
struct LandlockRuleset {
  uint64_t handled = 0;
  LandlockRule *rules = nullptr;
};
LandlockRule *landlock_enforced = nullptr;
uint64_t landlock_handled = 0;

[[maybe_unused]] constexpr uint64_t LL_EXECUTE = 1ull << 0;
[[maybe_unused]] constexpr uint64_t LL_WRITE_FILE = 1ull << 1;
[[maybe_unused]] constexpr uint64_t LL_READ_FILE = 1ull << 2;
[[maybe_unused]] constexpr uint64_t LL_READ_DIR = 1ull << 3;
[[maybe_unused]] constexpr uint64_t LL_TRUNCATE = 1ull << 13;

bool path_under(const char *path, const char *prefix) {
  size_t n = str_len(prefix);
  if (n == 1 && prefix[0] == '/')
    return path[0] == '/';
  return str_prefix(path, prefix) && (path[n] == '\0' || path[n] == '/');
}

void landlock_destroy(void *payload) {
  auto *ruleset = static_cast<LandlockRuleset *>(payload);
  LandlockRule *rule = ruleset->rules;
  while (rule != nullptr) {
    LandlockRule *next = rule->next;
    heap_free(rule->path);
    heap_free(rule);
    rule = next;
  }
  heap_free(ruleset);
}
int landlock_ready(Object *, int) { return 4; }
int64_t landlock_read(Object *, void *, size_t, int, int *error) {
  *error = EINVAL;
  return -1;
}

} // namespace

int landlock_create_ruleset_impl(const void *attr, size_t size,
                                 uint32_t flags) {
  checkpoint();
  if (attr == nullptr || size < 8)
    return -EINVAL;
  constexpr uint32_t LANDLOCK_CREATE_RULESET_VERSION_V = 1;
  if ((flags & LANDLOCK_CREATE_RULESET_VERSION_V) != 0)
    return 4; // ABI version this layer implements
  if (flags != 0)
    return -EINVAL;
  auto *ruleset = static_cast<LandlockRuleset *>(
      heap_alloc(sizeof(LandlockRuleset)));
  if (ruleset == nullptr)
    return -ENOMEM;
  *ruleset = LandlockRuleset{};
  ruleset->handled = load_u64(attr, 0);
  auto *obj = static_cast<Object *>(heap_alloc(sizeof(Object)));
  if (obj == nullptr) {
    landlock_destroy(ruleset);
    return -ENOMEM;
  }
  *obj = Object{};
  obj->tag = ext_shim::TAG_LANDLOCK;
  obj->payload = ruleset;
  obj->destroy = landlock_destroy;
  obj->read = landlock_read;
  obj->ready = landlock_ready;
  return alloc_object_fd(obj, O_CLOEXEC_V, false, false, nullptr);
}

int landlock_add_rule_impl(int ruleset_fd, int rule_type, const void *attr,
                           uint32_t flags) {
  checkpoint();
  (void)flags;
  Object *obj = object_of_fd(ruleset_fd, ext_shim::TAG_LANDLOCK);
  if (obj == nullptr)
    return fd_is_open(ruleset_fd) ? EINVAL : EBADF;
  if (rule_type != 1 /*LANDLOCK_RULE_PATH_BENEATH*/ || attr == nullptr)
    return EINVAL;
  // struct landlock_path_beneath_attr { __u64 allowed_access;
  // __s32 parent_fd; } (packed on the wire as 8+4).
  uint64_t allowed = load_u64(attr, 0);
  int parent_fd = static_cast<int32_t>(load_u32(attr, 8));
  const char *path = fd_path(parent_fd);
  if (path == nullptr)
    return EBADF;
  auto *ruleset = static_cast<LandlockRuleset *>(obj->payload);
  auto *rule = static_cast<LandlockRule *>(heap_alloc(sizeof(LandlockRule)));
  if (rule == nullptr)
    return ENOMEM;
  *rule = LandlockRule{};
  rule->path = str_dup(path);
  rule->allowed = allowed & ruleset->handled;
  rule->next = ruleset->rules;
  ruleset->rules = rule;
  return 0;
}

int landlock_restrict_self_impl(int ruleset_fd, uint32_t flags) {
  checkpoint();
  (void)flags;
  Object *obj = object_of_fd(ruleset_fd, ext_shim::TAG_LANDLOCK);
  if (obj == nullptr)
    return fd_is_open(ruleset_fd) ? EINVAL : EBADF;
  auto *ruleset = static_cast<LandlockRuleset *>(obj->payload);
  landlock_handled |= ruleset->handled;
  for (LandlockRule *rule = ruleset->rules; rule != nullptr;
       rule = rule->next) {
    auto *copy = static_cast<LandlockRule *>(heap_alloc(sizeof(LandlockRule)));
    if (copy == nullptr)
      return ENOMEM;
    *copy = LandlockRule{};
    copy->path = str_dup(rule->path);
    copy->allowed = rule->allowed;
    copy->next = landlock_enforced;
    landlock_enforced = copy;
  }
  return 0;
}

// --- fanotify ------------------------------------------------------------------

namespace {

[[maybe_unused]] constexpr uint64_t FAN_ACCESS_V = 0x00000001;
[[maybe_unused]] constexpr uint64_t FAN_MODIFY_V = 0x00000002;
[[maybe_unused]] constexpr uint64_t FAN_CLOSE_WRITE_V = 0x00000008;
[[maybe_unused]] constexpr uint64_t FAN_CLOSE_NOWRITE_V = 0x00000010;
[[maybe_unused]] constexpr uint64_t FAN_OPEN_V = 0x00000020;
[[maybe_unused]] constexpr uint64_t FAN_Q_OVERFLOW_V = 0x00004000;
[[maybe_unused]] constexpr uint64_t FAN_OPEN_PERM_V = 0x00010000;
[[maybe_unused]] constexpr uint64_t FAN_ACCESS_PERM_V = 0x00020000;
[[maybe_unused]] constexpr uint64_t FAN_ONDIR_V = 0x40000000;
[[maybe_unused]] constexpr uint64_t FAN_EVENT_ON_CHILD_V = 0x08000000;
[[maybe_unused]] constexpr uint64_t FAN_PERM_MASK = FAN_OPEN_PERM_V | FAN_ACCESS_PERM_V;

struct FanMark {
  char *path = nullptr;
  uint64_t mask = 0;
  bool exists = false;
  int64_t size = -1;
  int64_t mtime = -1;
  FanMark *next = nullptr;
};
struct FanEvent {
  uint64_t mask = 0;
  int fd = -1; // permission events: response token fd
  char *path = nullptr;
  FanEvent *next = nullptr;
};
struct Fanotify {
  FanMark *marks = nullptr;
  FanEvent *queue_head = nullptr;
  FanEvent *queue_tail = nullptr;
  unsigned queue_count = 0;
  volatile int32_t perm_response = -1; // -1 waiting, 1 allow, 2 deny
  int perm_token = -1;
};
Fanotify *fanotify_registry[32];
volatile int32_t fanotify_token_counter = 0;

void fan_queue(Fanotify *fan, uint64_t mask, int fd, const char *path) {
  if (fan->queue_count > 4096) {
    mask = FAN_Q_OVERFLOW_V;
    fd = -1;
  }
  auto *event = static_cast<FanEvent *>(heap_alloc(sizeof(FanEvent)));
  if (event == nullptr)
    return;
  *event = FanEvent{};
  event->mask = mask;
  event->fd = fd;
  event->path = path != nullptr ? str_dup(path) : nullptr;
  if (fan->queue_tail != nullptr)
    fan->queue_tail->next = event;
  else
    fan->queue_head = event;
  fan->queue_tail = event;
  ++fan->queue_count;
}

void fan_poll(Fanotify *fan) {
  for (FanMark *mark = fan->marks; mark != nullptr; mark = mark->next) {
    StatResult stat{};
    int rc = stat_at(AT_FDCWD_VALUE, mark->path, &stat);
    bool exists = rc == 0;
    if (exists && !mark->exists && (mark->mask & FAN_OPEN_V) != 0)
      fan_queue(fan, FAN_OPEN_V, -1, mark->path);
    if (!exists && mark->exists)
      fan_queue(fan, FAN_CLOSE_WRITE_V, -1, mark->path);
    if (exists && mark->exists &&
        (stat.size != mark->size || stat.mtime_sec != mark->mtime) &&
        (mark->mask & FAN_MODIFY_V) != 0)
      fan_queue(fan, FAN_MODIFY_V, -1, mark->path);
    mark->exists = exists;
    if (exists) {
      mark->size = stat.size;
      mark->mtime = stat.mtime_sec;
    }
  }
}

void fan_destroy(void *payload) {
  auto *fan = static_cast<Fanotify *>(payload);
  for (auto &slot : fanotify_registry)
    if (slot == fan)
      slot = nullptr;
  FanMark *mark = fan->marks;
  while (mark != nullptr) {
    FanMark *next = mark->next;
    heap_free(mark->path);
    heap_free(mark);
    mark = next;
  }
  FanEvent *event = fan->queue_head;
  while (event != nullptr) {
    FanEvent *next = event->next;
    heap_free(event->path);
    heap_free(event);
    event = next;
  }
  heap_free(fan);
}
int fan_ready(Object *obj, int want) {
  if ((want & 1) == 0)
    return 0;
  auto *fan = static_cast<Fanotify *>(obj->payload);
  fan_poll(fan);
  return fan->queue_count > 0 ? 1 : 0;
}
int64_t fan_read(Object *obj, void *buf, size_t count, int nonblock,
                 int *error) {
  auto *fan = static_cast<Fanotify *>(obj->payload);
  // struct fanotify_event_metadata is 24 bytes.
  if (count < 24) {
    *error = EINVAL;
    return -1;
  }
  for (;;) {
    fan_poll(fan);
    if (fan->queue_head != nullptr)
      break;
    if (nonblock || obj->nonblock) {
      *error = EAGAIN;
      return -1;
    }
    checkpoint();
    ::Sleep(5);
  }
  size_t used = 0;
  while (fan->queue_head != nullptr && used + 24 <= count) {
    FanEvent *event = fan->queue_head;
    fan->queue_head = event->next;
    if (fan->queue_head == nullptr)
      fan->queue_tail = nullptr;
    --fan->queue_count;
    auto *out = static_cast<unsigned char *>(buf) + used;
    mem_zero(out, 24);
    store_u32(out, 0, 24);      // event_len
    out[4] = 3;                 // vers
    out[6] = 24;                // metadata_len (u16 at offset 6)
    store_u64(out, 8, event->mask);
    store_u32(out, 16, static_cast<uint32_t>(event->fd));
    store_u32(out, 20, static_cast<uint32_t>(proc_self_pid()));
    used += 24;
    heap_free(event->path);
    heap_free(event);
  }
  return static_cast<int64_t>(used);
}
int64_t fan_write(Object *obj, const void *buf, size_t count, int,
                  int *error) {
  auto *fan = static_cast<Fanotify *>(obj->payload);
  // struct fanotify_response { int fd; __u32 response; }
  if (count < 8) {
    *error = EINVAL;
    return -1;
  }
  int token = static_cast<int32_t>(load_u32(buf, 0));
  uint32_t response = load_u32(buf, 4);
  if (token == fan->perm_token) {
    ::InterlockedExchange(&fan->perm_response,
                          response == 1 /*FAN_ALLOW*/ ? 1 : 2);
  }
  return 8;
}

} // namespace

int fanotify_init_impl(unsigned flags, unsigned event_f_flags) {
  checkpoint();
  (void)event_f_flags;
  auto *fan = static_cast<Fanotify *>(heap_alloc(sizeof(Fanotify)));
  if (fan == nullptr)
    return -ENOMEM;
  *fan = Fanotify{};
  for (auto &slot : fanotify_registry)
    if (slot == nullptr) {
      slot = fan;
      break;
    }
  auto *obj = static_cast<Object *>(heap_alloc(sizeof(Object)));
  if (obj == nullptr) {
    fan_destroy(fan);
    return -ENOMEM;
  }
  *obj = Object{};
  obj->tag = ext_shim::TAG_FANOTIFY;
  obj->nonblock = (flags & 0x800 /*FAN_NONBLOCK*/) != 0;
  obj->payload = fan;
  obj->destroy = fan_destroy;
  obj->read = fan_read;
  obj->write = fan_write;
  obj->ready = fan_ready;
  int fd_flags = O_RDWR_V | O_CLOEXEC_V |
                 (obj->nonblock ? O_NONBLOCK_V : 0);
  return alloc_object_fd(obj, fd_flags, true, true, nullptr);
}

int fanotify_mark_impl(int fd, unsigned flags, uint64_t mask, int dirfd,
                       const char *path) {
  checkpoint();
  Object *obj = object_of_fd(fd, ext_shim::TAG_FANOTIFY);
  if (obj == nullptr)
    return fd_is_open(fd) ? EINVAL : EBADF;
  auto *fan = static_cast<Fanotify *>(obj->payload);
  constexpr unsigned FAN_MARK_ADD_V = 0x00000001;
  constexpr unsigned FAN_MARK_REMOVE_V = 0x00000002;
  constexpr unsigned FAN_MARK_FLUSH_V = 0x00000080;
  if ((flags & FAN_MARK_FLUSH_V) != 0) {
    FanMark *mark = fan->marks;
    while (mark != nullptr) {
      FanMark *next = mark->next;
      heap_free(mark->path);
      heap_free(mark);
      mark = next;
    }
    fan->marks = nullptr;
    return 0;
  }
  if (path == nullptr && dirfd < 0)
    return EINVAL;
  char *resolved = nullptr;
  if (path != nullptr) {
    int error = 0;
    resolved = resolve_at(dirfd, path, &error);
    if (resolved == nullptr)
      return error;
  } else {
    const char *dir_path = fd_path(dirfd);
    if (dir_path == nullptr)
      return EBADF;
    resolved = str_dup(dir_path);
  }
  if ((flags & FAN_MARK_REMOVE_V) != 0) {
    FanMark **link = &fan->marks;
    while (*link != nullptr) {
      if (str_eq((*link)->path, resolved)) {
        FanMark *dead = *link;
        *link = dead->next;
        heap_free(dead->path);
        heap_free(dead);
        heap_free(resolved);
        return 0;
      }
      link = &(*link)->next;
    }
    heap_free(resolved);
    return ENOENT;
  }
  if ((flags & FAN_MARK_ADD_V) == 0) {
    heap_free(resolved);
    return EINVAL;
  }
  for (FanMark *mark = fan->marks; mark != nullptr; mark = mark->next)
    if (str_eq(mark->path, resolved)) {
      mark->mask |= mask;
      heap_free(resolved);
      return 0;
    }
  auto *mark = static_cast<FanMark *>(heap_alloc(sizeof(FanMark)));
  if (mark == nullptr) {
    heap_free(resolved);
    return ENOMEM;
  }
  *mark = FanMark{};
  mark->path = resolved;
  mark->mask = mask;
  StatResult stat{};
  if (stat_at(AT_FDCWD_VALUE, resolved, &stat) == 0) {
    mark->exists = true;
    mark->size = stat.size;
    mark->mtime = stat.mtime_sec;
  }
  mark->next = fan->marks;
  fan->marks = mark;
  return 0;
}

// --- perf_event ------------------------------------------------------------------

namespace {

struct Perf {
  uint32_t type = 0;
  uint64_t config = 0;
  uint64_t sample_period = 0;
  uint64_t sample_type = 0;
  uint64_t read_format = 0;
  volatile int32_t enabled = 1;
  volatile int32_t stop = 0;
  uint64_t counter = 0;
  int64_t start_ns = 0;
  unsigned char *ring = nullptr; // 1 page header + 8 pages data
  size_t ring_size = 0;
  uint64_t ring_head = 0; // consumer
  uint64_t ring_tail = 0; // producer (mirrored in header page)
};

void perf_write_record(Perf *perf, uint32_t type, const void *payload,
                       size_t payload_len) {
  size_t record_len = 8 + payload_len;
  size_t data_size = perf->ring_size - 4096;
  unsigned char *data = perf->ring + 4096;
  uint64_t tail = perf->ring_tail;
  // Records wrap by splitting; the reader reassembles by the
  // same rule (documented in linux/perf_event.h).
  unsigned char header[8];
  store_u32(header, 0, type);
  store_u32(header + 4, 0, 0); // misc
  // size is u16 at offset 6
  header[6] = static_cast<unsigned char>(record_len & 0xff);
  header[7] = static_cast<unsigned char>((record_len >> 8) & 0xff);
  for (size_t i = 0; i < record_len; ++i) {
    unsigned char byte = i < 8
                             ? header[i]
                             : static_cast<const unsigned char *>(payload)[i - 8];
    data[(tail + i) % data_size] = byte;
  }
  perf->ring_tail = tail + record_len;
  store_u64(perf->ring, 1024, perf->ring_tail); // data_tail
  store_u64(perf->ring, 1032, perf->ring_head); // data_head mirror
}

DWORD perf_sampler(void *param) {
  auto *perf = static_cast<Perf *>(param);
  int64_t period_ns = perf->sample_period > 0
                          ? static_cast<int64_t>(perf->sample_period)
                          : 10000000LL;
  if (period_ns < 1000000LL)
    period_ns = 1000000LL;
  while (perf->stop == 0) {
    ::Sleep(static_cast<DWORD>(period_ns / 1000000LL));
    if (perf->enabled == 0 || perf->stop != 0)
      continue;
    ++perf->counter;
    // PERF_RECORD_SAMPLE (9) with PERF_SAMPLE_TIME payload.
    uint64_t payload[2] = {static_cast<uint64_t>(monotonic_ns()),
                           static_cast<uint64_t>(proc_self_pid())};
    perf_write_record(perf, 9, payload, sizeof(payload));
  }
  return 0;
}

void perf_destroy(void *payload) {
  auto *perf = static_cast<Perf *>(payload);
  ::InterlockedExchange(&perf->stop, 1);
  ::Sleep(2);
  heap_free(perf->ring);
  heap_free(perf);
}
int perf_ready(Object *obj, int want) {
  if ((want & 1) == 0)
    return 0;
  auto *perf = static_cast<Perf *>(obj->payload);
  return perf->ring_tail > perf->ring_head ? 1 : 0;
}
int64_t perf_read(Object *obj, void *buf, size_t count, int nonblock,
                  int *error) {
  auto *perf = static_cast<Perf *>(obj->payload);
  if (perf->sample_period == 0) {
    // Counting mode: read returns the counter value.
    if (count < 8) {
      *error = EINVAL;
      return -1;
    }
    uint64_t value;
    if (perf->type == 1 && perf->config == 2) // page-faults approx
      value = perf->counter;
    else
      value = static_cast<uint64_t>(
          (monotonic_ns() - perf->start_ns) / 1000); // cpu-clock us
    store_u64(buf, 0, value);
    size_t used = 8;
    if ((perf->read_format & 1) != 0 && count >= 24) {
      // PERF_FORMAT_TOTAL_TIME_ENABLED/RUNNING
      store_u64(buf, 8, value);
      store_u64(buf, 16, value);
      used = 24;
    }
    return static_cast<int64_t>(used);
  }
  for (;;) {
    if (perf->ring_tail > perf->ring_head)
      break;
    if (nonblock || obj->nonblock) {
      *error = EAGAIN;
      return -1;
    }
    checkpoint();
    ::Sleep(2);
  }
  size_t data_size = perf->ring_size - 4096;
  unsigned char *data = perf->ring + 4096;
  size_t available = static_cast<size_t>(perf->ring_tail - perf->ring_head);
  size_t used = count < available ? count : available;
  for (size_t i = 0; i < used; ++i)
    static_cast<unsigned char *>(buf)[i] =
        data[(perf->ring_head + i) % data_size];
  perf->ring_head += used;
  store_u64(perf->ring, 1032, perf->ring_head);
  return static_cast<int64_t>(used);
}

} // namespace

int perf_event_open_impl(void *attr, int32_t pid, int cpu, int group_fd,
                         unsigned long flags) {
  checkpoint_syscall(364 /*perf_event_open*/, 0, 0, 0);
  (void)group_fd;
  (void)flags;
  if (attr == nullptr)
    return -EINVAL;
  if (cpu > 0)
    return -EINVAL; // single core: only cpu 0 / -1 exist
  if (pid > 0 && pid != proc_self_pid() && proc_kill(pid, 0) == ESRCH)
    return -ESRCH;
  auto *perf = static_cast<Perf *>(heap_alloc(sizeof(Perf)));
  if (perf == nullptr)
    return -ENOMEM;
  *perf = Perf{};
  perf->type = load_u32(attr, 0);
  perf->config = load_u64(attr, 8);
  perf->sample_period = load_u64(attr, 16);
  perf->sample_type = load_u64(attr, 24);
  perf->read_format = load_u64(attr, 32);
  perf->start_ns = monotonic_ns();
  // PERF_TYPE_HARDWARE=0 (cpu-cycles etc. -> timer), SOFTWARE=1,
  // TRACEPOINT=2 / HW_CACHE=3 / RAW=4 / BREAKPOINT=5 have no
  // software counterpart here.
  if (perf->type > 1) {
    heap_free(perf);
    return -EINVAL;
  }
  perf->ring_size = 4096 * 9;
  perf->ring = static_cast<unsigned char *>(heap_alloc(perf->ring_size));
  if (perf->ring == nullptr) {
    heap_free(perf);
    return -ENOMEM;
  }
  mem_zero(perf->ring, perf->ring_size);
  store_u32(perf->ring, 0, 1);    // version
  store_u32(perf->ring, 4, 0);    // compat_version
  store_u32(perf->ring, 8, 1024); // lock (unused)
  store_u32(perf->ring, 12, 4096);// index
  store_u64(perf->ring, 1024, 0); // data_tail
  store_u64(perf->ring, 1032, 0); // data_head
  store_u64(perf->ring, 1040, 4096);        // data_offset
  store_u64(perf->ring, 1048, perf->ring_size - 4096); // data_size
  auto *obj = static_cast<Object *>(heap_alloc(sizeof(Object)));
  if (obj == nullptr) {
    perf_destroy(perf);
    return -ENOMEM;
  }
  *obj = Object{};
  obj->tag = ext_shim::TAG_PERF;
  obj->nonblock = (flags & 0x800 /*PERF_FLAG_FD_NONBLOCK-ish*/) != 0;
  obj->payload = perf;
  obj->destroy = perf_destroy;
  obj->read = perf_read;
  obj->ready = perf_ready;
  int fd = alloc_object_fd(obj, O_CLOEXEC_V | O_RDWR_V, true, true,
                           nullptr);
  if (fd >= 0 && perf->sample_period > 0)
    spawn_thread(perf_sampler, perf, 64 * 1024);
  return fd;
}

} // namespace posix2
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

extern "C" {

int __wince_posix2_seccomp_prctl(int option, unsigned long arg2,
                                 unsigned long arg3) {
  using namespace LIBC_NAMESPACE::wince::posix2;
  if (option == 38) { // PR_SET_NO_NEW_PRIVS
    if (arg2 != 1)
      return -1;
    internal::seccomp_set_no_new_privs();
    return 0;
  }
  if (option == 21) // PR_GET_SECCOMP: 0 none, 1 strict, 2 filter
    return seccomp_strict ? 1 : seccomp_filters != nullptr ? 2 : 0;
  if (option == 22) { // PR_SET_SECCOMP: arg2 mode, arg3 filter
    if (arg2 == 1)
      return seccomp_impl(0, 0, nullptr) == 0 ? 0 : -1;
    if (arg2 == 2)
      return seccomp_impl(1, 0, reinterpret_cast<void *>(arg3)) == 0 ? 0
                                                                     : -1;
  }
  return -1;
}

// Seccomp evaluation at checkpoint_syscall (posix2_debug.cpp).
int __wince_posix2_seccomp_check(int nr, uint64_t a0, uint64_t a1,
                                 uint64_t a2, uint64_t a3, uint64_t a4,
                                 uint64_t a5) {
  using namespace LIBC_NAMESPACE::wince::posix2;
  // Strict mode: read/write/exit/sigreturn only (ARM numbers).
  if (seccomp_strict) {
    if (nr == 3 || nr == 4 || nr == 1 || nr == 119)
      return 0;
    __wince_exit_process(128 + 9);
  }
  if (seccomp_filters == nullptr)
    return 0;
  // struct seccomp_data { int nr; __u32 arch; __u64 ip; __u64 args[6]; }
  unsigned char data[64] = {};
  auto store32 = [&](size_t offset, uint32_t value) {
    LIBC_NAMESPACE::wince::posix2::internal::mem_copy(data + offset, &value,
                                                      4);
  };
  auto store64 = [&](size_t offset, uint64_t value) {
    LIBC_NAMESPACE::wince::posix2::internal::mem_copy(data + offset, &value,
                                                      8);
  };
  store32(0, static_cast<uint32_t>(nr));
  store32(4, 0x40000028u); // AUDIT_ARCH_ARM
  store64(8, reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
  store64(16, a0);
  store64(24, a1);
  store64(32, a2);
  store64(40, a3);
  store64(48, a4);
  store64(56, a5);
  uint32_t action = 0x7fff0000u;
  for (SeccompFilter *filter = seccomp_filters; filter != nullptr;
       filter = filter->next) {
    uint32_t result = classic_bpf_run(filter->prog, filter->len, data,
                                      sizeof(data));
    // Most restrictive wins (lowest action value, as in kernel).
    if (result < action)
      action = result;
  }
  switch (action & 0xffff0000u) {
  case 0x7fff0000u: // ALLOW
  case 0x7ffc0000u: // LOG
    return 0;
  case 0x00050000u: { // ERRNO: surface as the checkpoint's errno
                      // by terminating the call path with raise of
                      // the documented behaviour: store and return.
    return static_cast<int>(action & 0xffff);
  }
  case 0x00030000u: // TRAP
    raise(31 /*SIGSYS*/);
    return 0;
  default: // KILL_PROCESS / KILL_THREAD / TRACE / USER_NOTIF
    __wince_exit_process(128 + 31);
  }
}

// Open-time enforcement: read-only mounts, landlock, fanotify
// permission events.  Called from fd_open_flags (fd.cpp).
int __wince_posix2_path_check(const char *resolved, int write_access) {
  using namespace LIBC_NAMESPACE::wince::posix2;
  using namespace LIBC_NAMESPACE::wince::posix2::internal;
  if (resolved == nullptr)
    return 0;
  if (write_access != 0 && mount_readonly_for(resolved))
    return EROFS;
  if (landlock_handled != 0) {
    uint64_t needed = write_access != 0
                          ? (LL_WRITE_FILE | LL_TRUNCATE)
                          : (LL_READ_FILE | LL_READ_DIR | LL_EXECUTE);
    if ((landlock_handled & needed) != 0) {
      bool allowed = false;
      for (LandlockRule *rule = landlock_enforced; rule != nullptr;
           rule = rule->next) {
        if (!path_under(resolved, rule->path))
          continue;
        if (write_access != 0) {
          if ((rule->allowed & LL_WRITE_FILE) != 0)
            allowed = true;
        } else if ((rule->allowed &
                    (LL_READ_FILE | LL_READ_DIR | LL_EXECUTE)) != 0) {
          allowed = true;
        }
      }
      if (!allowed)
        return EACCES;
    }
  }
  for (auto *fan : fanotify_registry) {
    if (fan == nullptr)
      continue;
    for (FanMark *mark = fan->marks; mark != nullptr; mark = mark->next) {
      if (!path_under(resolved, mark->path))
        continue;
      if ((mark->mask & FAN_OPEN_V) != 0)
        fan_queue(fan, FAN_OPEN_V, -1, resolved);
      if ((mark->mask & FAN_PERM_MASK) != 0) {
        int token = ::InterlockedIncrement(&fanotify_token_counter);
        fan->perm_token = token;
        ::InterlockedExchange(&fan->perm_response, -1);
        fan_queue(fan, mark->mask & FAN_PERM_MASK, token, resolved);
        // Bounded wait for the listener's answer; on timeout the
        // open is denied (stated in sys/fanotify.h).
        for (int i = 0; i < 1000 && fan->perm_response < 0; ++i)
          ::Sleep(2);
        if (fan->perm_response != 1)
          return EPERM;
      }
    }
  }
  return 0;
}

} // extern "C"

extern "C" void *__wince_posix2_mmap_perf(int fd, int64_t offset,
                                          size_t length) {
  using namespace LIBC_NAMESPACE::wince::posix2;
  (void)length;
  if (offset != 0)
    return nullptr;
  auto *obj = internal::object_of_fd(
      fd, LIBC_NAMESPACE::wince::ext_shim::TAG_PERF);
  if (obj == nullptr)
    return nullptr;
  return static_cast<Perf *>(obj->payload)->ring;
}
