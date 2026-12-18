//===-- WinCE kqueue / mqueue / aio --------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Items 2, 3 and 4 of posix2.h.
//
// kqueue is translated onto the same readiness engine epoll uses
// (fd_ready_mask): EVFILT_READ/WRITE are readiness, EVFILT_TIMER a
// deadline, EVFILT_VNODE stat polling (as inotify), EVFILT_PROC
// child exit/stop through the job-control state, EVFILT_SIGNAL the
// consumable-signal sources (pending set, SIGCHLD), EVFILT_USER a
// NOTE_TRIGGER latch.  EV_ONESHOT/EV_CLEAR/EV_DISPATCH/EV_RECEIPT
// are honoured.
//
// mqueue is a file-backed priority queue: named queues live in
// <temp>/.wince-mq-<name> serialised by a named mutex, so they are
// cross-process; the fd is an EXT object so poll/epoll/kqueue see
// readability/writability.  Payloads are stored in the file, hence
// the documented caps (mq_maxmsg <= 1024, mq_msgsize <= 65536).
//
// aio is a bounded thread pool over pread/pwrite/fsync with
// SIGEV_SIGNAL/SIGEV_THREAD completion and lio_listio.

#include "src/__support/OSUtil/wince/posix2_internal.h"

#include "src/__support/OSUtil/wince/process.h"
#include "src/signal/wince/signal_state.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace posix2 {
namespace {

using namespace internal;

void notify_sigev(int kind, int sig, void (*fn)(void *), void *arg) {
  if (kind == 1 && sig > 0)
    raise(sig);
  else if (kind == 2 && fn != nullptr) {
    struct Call {
      void (*fn)(void *);
      void *arg;
    };
    auto *call = static_cast<Call *>(heap_alloc(sizeof(Call)));
    if (call == nullptr)
      return;
    call->fn = fn;
    call->arg = arg;
    auto trampoline = [](void *param) -> DWORD {
      auto *c = static_cast<Call *>(param);
      c->fn(c->arg);
      heap_free(c);
      return 0;
    };
    if (!spawn_thread(trampoline, call, 64 * 1024))
      heap_free(call);
  }
}

// --- kqueue ------------------------------------------------------------------

[[maybe_unused]] constexpr int16_t EVFILT_READ_V = -1;
[[maybe_unused]] constexpr int16_t EVFILT_WRITE_V = -2;
[[maybe_unused]] constexpr int16_t EVFILT_VNODE_V = -4;
[[maybe_unused]] constexpr int16_t EVFILT_PROC_V = -5;
[[maybe_unused]] constexpr int16_t EVFILT_SIGNAL_V = -6;
[[maybe_unused]] constexpr int16_t EVFILT_TIMER_V = -7;
[[maybe_unused]] constexpr int16_t EVFILT_USER_V = -10;
[[maybe_unused]] constexpr uint16_t EV_ADD_V = 0x0001;
[[maybe_unused]] constexpr uint16_t EV_DELETE_V = 0x0002;
[[maybe_unused]] constexpr uint16_t EV_ENABLE_V = 0x0004;
[[maybe_unused]] constexpr uint16_t EV_DISABLE_V = 0x0008;
[[maybe_unused]] constexpr uint16_t EV_ONESHOT_V = 0x0010;
[[maybe_unused]] constexpr uint16_t EV_CLEAR_V = 0x0020;
[[maybe_unused]] constexpr uint16_t EV_RECEIPT_V = 0x0040;
[[maybe_unused]] constexpr uint16_t EV_DISPATCH_V = 0x0080;
[[maybe_unused]] constexpr uint16_t EV_EOF_V = 0x8000;
[[maybe_unused]] constexpr uint16_t EV_ERROR_V = 0x4000;
[[maybe_unused]] constexpr uint32_t NOTE_TRIGGER_V = 0x01000000;
[[maybe_unused]] constexpr uint32_t NOTE_EXIT_V = 0x80000000;
[[maybe_unused]] constexpr uint32_t NOTE_WRITE_V = 0x00000002;
[[maybe_unused]] constexpr uint32_t NOTE_EXTEND_V = 0x00000004;
[[maybe_unused]] constexpr uint32_t NOTE_ATTRIB_V = 0x00000008;
[[maybe_unused]] constexpr uint32_t NOTE_DELETE_V = 0x00000001;
[[maybe_unused]] constexpr uint32_t NOTE_SECONDS_V = 0x00000001;
[[maybe_unused]] constexpr uint32_t NOTE_USECONDS_V = 0x00000002;
[[maybe_unused]] constexpr uint32_t NOTE_NSECONDS_V = 0x00000004;
[[maybe_unused]] constexpr uint32_t NOTE_ABSOLUTE_V = 0x00000008;

struct KReg {
  uintptr_t ident = 0;
  int16_t filter = 0;
  uint16_t flags = 0;
  uint32_t fflags = 0;
  void *udata = nullptr;
  bool enabled = true;
  bool was_ready = false;
  bool triggered = false; // EVFILT_USER latch
  int64_t deadline_ns = 0;
  int64_t interval_ns = 0;
  int64_t last_size = -1;
  int64_t last_mtime = -1;
  KReg *next = nullptr;
};
struct KQueue {
  KReg *regs = nullptr;
};

void kqueue_destroy(void *payload) {
  auto *kq = static_cast<KQueue *>(payload);
  KReg *reg = kq->regs;
  while (reg != nullptr) {
    KReg *next = reg->next;
    heap_free(reg);
    reg = next;
  }
  heap_free(kq);
}
int64_t kqueue_read(Object *, void *, size_t, int, int *error) {
  *error = EINVAL; // kevent() is the only read path, as with epoll
  return -1;
}
int kqueue_ready(Object *obj, int want) {
  if ((want & 1) == 0)
    return 0;
  auto *kq = static_cast<KQueue *>(obj->payload);
  int64_t now = monotonic_ns();
  for (KReg *reg = kq->regs; reg != nullptr; reg = reg->next) {
    if (!reg->enabled)
      continue;
    if (reg->filter == EVFILT_TIMER_V && reg->deadline_ns != 0 &&
        now >= reg->deadline_ns)
      return 1;
    if (reg->filter == EVFILT_USER_V && reg->triggered)
      return 1;
    if (reg->filter == EVFILT_READ_V &&
        (fd_ready_mask(static_cast<int>(reg->ident), 1) & 1) != 0)
      return 1;
    if (reg->filter == EVFILT_WRITE_V &&
        (fd_ready_mask(static_cast<int>(reg->ident), 2) & 2) != 0)
      return 1;
  }
  return 0;
}

KReg *find_reg(KQueue *kq, uintptr_t ident, int16_t filter) {
  for (KReg *reg = kq->regs; reg != nullptr; reg = reg->next)
    if (reg->ident == ident && reg->filter == filter)
      return reg;
  return nullptr;
}

} // namespace

int kqueue_impl() {
  checkpoint();
  auto *kq = static_cast<KQueue *>(heap_alloc(sizeof(KQueue)));
  if (kq == nullptr)
    return -ENOMEM;
  *kq = KQueue{};
  auto *obj = static_cast<Object *>(heap_alloc(sizeof(Object)));
  if (obj == nullptr) {
    heap_free(kq);
    return -ENOMEM;
  }
  *obj = Object{};
  obj->tag = ext_shim::TAG_KQUEUE;
  obj->payload = kq;
  obj->destroy = kqueue_destroy;
  obj->read = kqueue_read;
  obj->ready = kqueue_ready;
  return alloc_object_fd(obj, O_CLOEXEC_V, true, false, nullptr);
}

int kevent_impl(int kq_fd, const KEvent *changelist, int nchanges,
                KEvent *eventlist, int nevents, int64_t timeout_ns,
                bool has_timeout, int *count) {
  checkpoint();
  Object *obj = object_of_fd(kq_fd, ext_shim::TAG_KQUEUE);
  if (obj == nullptr)
    return fd_is_open(kq_fd) ? EINVAL : EBADF;
  auto *kq = static_cast<KQueue *>(obj->payload);
  *count = 0;

  // Apply changelist.
  for (int i = 0; i < nchanges; ++i) {
    const KEvent &change = changelist[i];
    KReg *reg = find_reg(kq, change.ident, change.filter);
    if ((change.flags & EV_DELETE_V) != 0) {
      if (reg == nullptr) {
        if ((change.flags & EV_RECEIPT_V) != 0 && *count < nevents) {
          eventlist[*count] = change;
          eventlist[*count].flags = EV_ERROR_V;
          eventlist[*count].data = ENOENT;
          ++*count;
        }
        continue;
      }
      KReg **link = &kq->regs;
      while (*link != reg)
        link = &(*link)->next;
      *link = reg->next;
      heap_free(reg);
      continue;
    }
    if ((change.flags & EV_ADD_V) != 0) {
      if (reg == nullptr) {
        reg = static_cast<KReg *>(heap_alloc(sizeof(KReg)));
        if (reg == nullptr)
          return ENOMEM;
        *reg = KReg{};
        reg->ident = change.ident;
        reg->filter = change.filter;
        reg->next = kq->regs;
        kq->regs = reg;
      }
      reg->flags = change.flags;
      reg->fflags = change.fflags;
      reg->udata = change.udata;
      reg->enabled = (change.flags & EV_DISABLE_V) == 0;
      reg->was_ready = false;
      if (change.filter == EVFILT_TIMER_V) {
        int64_t period = change.data;
        int64_t period_ns = period * 1000000LL; // default: ms
        if ((change.fflags & NOTE_SECONDS_V) != 0)
          period_ns = period * 1000000000LL;
        else if ((change.fflags & NOTE_USECONDS_V) != 0)
          period_ns = period * 1000LL;
        else if ((change.fflags & NOTE_NSECONDS_V) != 0)
          period_ns = period;
        if ((change.fflags & NOTE_ABSOLUTE_V) != 0) {
          reg->deadline_ns = period_ns;
          reg->interval_ns = 0;
        } else {
          reg->interval_ns = period_ns;
          reg->deadline_ns = monotonic_ns() + period_ns;
        }
      }
      if (change.filter == EVFILT_VNODE_V) {
        StatResult stat{};
        if (stat_fd(static_cast<int>(change.ident), &stat) == 0) {
          reg->last_size = stat.size;
          reg->last_mtime = stat.mtime_sec;
        }
      }
      if (change.filter == EVFILT_USER_V &&
          (change.fflags & NOTE_TRIGGER_V) != 0)
        reg->triggered = true;
      if ((change.flags & EV_RECEIPT_V) != 0 && *count < nevents) {
        eventlist[*count] = change;
        eventlist[*count].flags = EV_ERROR_V;
        eventlist[*count].data = 0;
        ++*count;
      }
      continue;
    }
    if (reg != nullptr) {
      if ((change.flags & EV_ENABLE_V) != 0)
        reg->enabled = true;
      if ((change.flags & EV_DISABLE_V) != 0)
        reg->enabled = false;
      if (change.filter == EVFILT_USER_V &&
          (change.fflags & NOTE_TRIGGER_V) != 0)
        reg->triggered = true;
    }
  }
  if (nevents <= 0)
    return 0;

  int64_t deadline = has_timeout ? monotonic_ns() + timeout_ns : 0;
  for (;;) {
    int found = *count;
    int64_t now = monotonic_ns();
    KReg **link = &kq->regs;
    while (*link != nullptr && found < nevents) {
      KReg *reg = *link;
      bool ready = false;
      intptr_t data = 0;
      uint32_t fflags = 0;
      uint16_t out_flags = 0;
      if (reg->enabled) {
        switch (reg->filter) {
        case EVFILT_READ_V: {
          int mask = fd_ready_mask(static_cast<int>(reg->ident), 1 | 4);
          ready = (mask & 5) != 0;
          if ((mask & 4) != 0)
            out_flags |= EV_EOF_V;
          StatResult stat{};
          data = stat_fd(static_cast<int>(reg->ident), &stat) == 0
                     ? static_cast<intptr_t>(stat.size)
                     : 1;
          break;
        }
        case EVFILT_WRITE_V: {
          int mask = fd_ready_mask(static_cast<int>(reg->ident), 2 | 4);
          ready = (mask & 6) != 0;
          if ((mask & 4) != 0)
            out_flags |= EV_EOF_V;
          data = 8192;
          break;
        }
        case EVFILT_TIMER_V:
          if (reg->deadline_ns != 0 && now >= reg->deadline_ns) {
            ready = true;
            if (reg->interval_ns > 0) {
              data = static_cast<intptr_t>(
                  (now - reg->deadline_ns) / reg->interval_ns + 1);
              reg->deadline_ns += data * reg->interval_ns;
            } else {
              data = 1;
              reg->deadline_ns = 0;
            }
          }
          break;
        case EVFILT_SIGNAL_V: {
          int sig = static_cast<int>(reg->ident);
          if (sig == 17 /*SIGCHLD*/ && proc_exited_child_count() > 0)
            ready = true;
          else if (sig > 0 && sig < NSIG &&
                   sigset_contains(signal_pending, sig)) {
            sigset_remove(signal_pending, sig);
            ready = true;
          }
          data = 1;
          break;
        }
        case EVFILT_PROC_V: {
          int32_t pid = static_cast<int32_t>(reg->ident);
          int sig = 0;
          int event = job_event(pid, &sig, false);
          if (proc_kill(pid, 0) == ESRCH) {
            ready = true;
            fflags = NOTE_EXIT_V;
          } else if (event == 1) {
            ready = true;
            fflags = 0x00000020; // NOTE_SIGNAL-ish stop report
            data = sig;
          }
          break;
        }
        case EVFILT_VNODE_V: {
          StatResult stat{};
          if (stat_fd(static_cast<int>(reg->ident), &stat) != 0) {
            ready = true;
            fflags = NOTE_DELETE_V;
          } else if (stat.size != reg->last_size ||
                     stat.mtime_sec != reg->last_mtime) {
            ready = true;
            fflags = NOTE_WRITE_V |
                     (stat.size > reg->last_size ? NOTE_EXTEND_V : 0) |
                     NOTE_ATTRIB_V;
            reg->last_size = stat.size;
            reg->last_mtime = stat.mtime_sec;
          }
          break;
        }
        case EVFILT_USER_V:
          ready = reg->triggered;
          if (ready)
            reg->triggered = false;
          break;
        default:
          break;
        }
      }
      if (ready && (reg->flags & EV_CLEAR_V) != 0 && reg->was_ready &&
          reg->filter != EVFILT_TIMER_V && reg->filter != EVFILT_USER_V)
        ready = false; // edge already reported
      reg->was_ready = ready || reg->was_ready;
      if (!ready) {
        reg->was_ready = false;
        link = &reg->next;
        continue;
      }
      eventlist[found].ident = reg->ident;
      eventlist[found].filter = reg->filter;
      eventlist[found].flags = out_flags;
      eventlist[found].fflags = fflags;
      eventlist[found].data = data;
      eventlist[found].udata = reg->udata;
      ++found;
      if ((reg->flags & EV_ONESHOT_V) != 0) {
        *link = reg->next;
        heap_free(reg);
        continue;
      }
      if ((reg->flags & EV_DISPATCH_V) != 0)
        reg->enabled = false;
      link = &reg->next;
    }
    if (found > *count || (has_timeout && monotonic_ns() >= deadline)) {
      *count = found;
      return 0;
    }
    if (has_timeout && timeout_ns == 0) {
      *count = found;
      return 0;
    }
    ::Sleep(2);
  }
}

// --- mqueue --------------------------------------------------------------------

namespace {

[[maybe_unused]] constexpr long MQ_MAXMSG_CAP = 1024;
[[maybe_unused]] constexpr long MQ_MSGSIZE_CAP = 65536;

struct MqRecord {
  unsigned prio = 0;
  uint64_t seq = 0;
  unsigned char *data = nullptr;
  size_t len = 0;
  MqRecord *next = nullptr;
};
struct MqQueue {
  long maxmsg = 10;
  long msgsize = 8192;
  uint64_t next_seq = 1;
  MqRecord *records = nullptr; // sorted: prio desc, seq asc
  long count = 0;
};
struct MqPayload {
  char *name = nullptr; // sanitised
  char *path = nullptr;
  bool nonblock = false;
  int notify_kind = 0;
  int notify_sig = 0;
  void (*notify_fn)(void *) = nullptr;
  void *notify_arg = nullptr;
};
int mq_send_payload(MqPayload *mq, const char *msg, size_t len,
                    unsigned prio, int64_t deadline_ns);
int mq_receive_payload(MqPayload *mq, char *msg, size_t len, unsigned *prio,
                       int64_t deadline_ns, size_t *done);
// In-process notify registrations, checked on send.
MqPayload *mq_notify_registry[64];

char *mq_sanitise(const char *name) {
  if (name == nullptr || name[0] != '/')
    return nullptr;
  const char *ns = getenv("WINCE_NS_IPC");
  size_t cap = str_len(name) + 32;
  auto *out = static_cast<char *>(heap_alloc(cap));
  if (out == nullptr)
    return nullptr;
  size_t len = 0;
  if (ns != nullptr) {
    for (size_t i = 0; ns[i] != '\0'; ++i)
      out[len++] = ns[i];
    out[len++] = '-';
  }
  for (size_t i = 1; name[i] != '\0'; ++i) {
    char c = name[i];
    if (c == '/' || c == '\\' || c == ':')
      c = '_';
    out[len++] = c;
  }
  out[len] = '\0';
  if (len == 0) {
    heap_free(out);
    return nullptr;
  }
  return out;
}

void mq_free_queue(MqQueue *queue) {
  MqRecord *record = queue->records;
  while (record != nullptr) {
    MqRecord *next = record->next;
    heap_free(record->data);
    heap_free(record);
    record = next;
  }
  heap_free(queue);
}

// Caller holds the named mutex.  File format:
//   "MQ1 <maxmsg> <msgsize> <next_seq>\n"
//   per record: "<prio> <len> <seq>\n" <payload bytes> "\n"
int mq_load(const char *path, MqQueue **out) {
  *out = nullptr;
  unsigned char *data = nullptr;
  size_t len = 0;
  int rc = read_file(path, &data, &len);
  if (rc != 0)
    return rc;
  auto *queue = static_cast<MqQueue *>(heap_alloc(sizeof(MqQueue)));
  if (queue == nullptr) {
    heap_free(data);
    return ENOMEM;
  }
  *queue = MqQueue{};
  size_t pos = 0;
  auto read_line = [&](char *buf, size_t cap) -> bool {
    size_t n = 0;
    while (pos < len && data[pos] != '\n') {
      if (n + 1 < cap)
        buf[n++] = static_cast<char>(data[pos]);
      ++pos;
    }
    if (pos < len)
      ++pos;
    buf[n] = '\0';
    return n > 0;
  };
  char line[128];
  if (!read_line(line, sizeof(line)) || !str_prefix(line, "MQ1 ")) {
    heap_free(data);
    mq_free_queue(queue);
    return EINVAL;
  }
  {
    const char *p = line + 4;
    int64_t value = 0;
    parse_i64(p, &value);
    queue->maxmsg = static_cast<long>(value);
    while (*p != '\0' && *p != ' ')
      ++p;
    while (*p == ' ')
      ++p;
    parse_i64(p, &value);
    queue->msgsize = static_cast<long>(value);
    while (*p != '\0' && *p != ' ')
      ++p;
    while (*p == ' ')
      ++p;
    parse_i64(p, &value);
    queue->next_seq = static_cast<uint64_t>(value);
  }
  while (pos < len) {
    if (!read_line(line, sizeof(line)))
      break;
    int64_t prio = 0, rlen = 0, seq = 0;
    const char *p = line;
    parse_i64(p, &prio);
    while (*p != '\0' && *p != ' ')
      ++p;
    while (*p == ' ')
      ++p;
    parse_i64(p, &rlen);
    while (*p != '\0' && *p != ' ')
      ++p;
    while (*p == ' ')
      ++p;
    parse_i64(p, &seq);
    if (rlen < 0 || pos + static_cast<size_t>(rlen) > len)
      break;
    auto *record = static_cast<MqRecord *>(heap_alloc(sizeof(MqRecord)));
    if (record == nullptr)
      break;
    *record = MqRecord{};
    record->prio = static_cast<unsigned>(prio);
    record->seq = static_cast<uint64_t>(seq);
    record->len = static_cast<size_t>(rlen);
    record->data = static_cast<unsigned char *>(heap_alloc(rlen > 0 ? static_cast<size_t>(rlen) : 1));
    if (record->data != nullptr)
      mem_copy(record->data, data + pos, record->len);
    pos += record->len + 1; // payload + newline
    // Insert sorted.
    MqRecord **link = &queue->records;
    while (*link != nullptr &&
           ((*link)->prio > record->prio ||
            ((*link)->prio == record->prio && (*link)->seq < record->seq)))
      link = &(*link)->next;
    record->next = *link;
    *link = record;
    ++queue->count;
  }
  heap_free(data);
  *out = queue;
  return 0;
}

int mq_store(const char *path, MqQueue *queue) {
  size_t cap = 256;
  for (MqRecord *r = queue->records; r != nullptr; r = r->next)
    cap += r->len + 64;
  auto *buf = static_cast<unsigned char *>(heap_alloc(cap));
  if (buf == nullptr)
    return ENOMEM;
  size_t len = 0;
  char line[128] = "MQ1 ";
  size_t llen = append_i64(line, 4, queue->maxmsg);
  line[llen++] = ' ';
  line[llen] = '\0';
  llen = append_i64(line, llen, queue->msgsize);
  line[llen++] = ' ';
  line[llen] = '\0';
  llen = append_i64(line, llen, static_cast<int64_t>(queue->next_seq));
  line[llen++] = '\n';
  mem_copy(buf + len, line, llen);
  len += llen;
  for (MqRecord *r = queue->records; r != nullptr; r = r->next) {
    llen = append_i64(line, 0, r->prio);
    line[llen++] = ' ';
    line[llen] = '\0';
    llen = append_i64(line, llen, static_cast<int64_t>(r->len));
    line[llen++] = ' ';
    line[llen] = '\0';
    llen = append_i64(line, llen, static_cast<int64_t>(r->seq));
    line[llen++] = '\n';
    mem_copy(buf + len, line, llen);
    len += llen;
    mem_copy(buf + len, r->data, r->len);
    len += r->len;
    buf[len++] = '\n';
  }
  int rc = write_file(path, buf, len, false);
  heap_free(buf);
  return rc;
}

MqPayload *mq_of_fd(int fd) {
  Object *obj = object_of_fd(fd, ext_shim::TAG_MQUEUE);
  return obj != nullptr ? static_cast<MqPayload *>(obj->payload) : nullptr;
}

void mq_destroy(void *payload) {
  auto *mq = static_cast<MqPayload *>(payload);
  for (auto &slot : mq_notify_registry)
    if (slot == mq)
      slot = nullptr;
  heap_free(mq->name);
  heap_free(mq->path);
  heap_free(mq);
}
int mq_ready(Object *obj, int want) {
  auto *mq = static_cast<MqPayload *>(obj->payload);
  HANDLE mutex = named_mutex(mq->name);
  mutex_lock(mutex);
  MqQueue *queue = nullptr;
  int rc = mq_load(mq->path, &queue);
  int ready = 0;
  if (rc == 0) {
    if ((want & 1) != 0 && queue->count > 0)
      ready |= 1;
    if ((want & 2) != 0 && queue->count < queue->maxmsg)
      ready |= 2;
    mq_free_queue(queue);
  } else {
    ready = 4;
  }
  mutex_unlock(mutex);
  if (mutex != nullptr)
    ::CloseHandle(mutex);
  return ready;
}
int64_t mq_read(Object *obj, void *buf, size_t count, int nonblock,
                int *error) {
  // fd is recovered through the object identity is not available;
  // read(2) on an mqd is mq_receive with the fd's nonblock state.
  auto *mq = static_cast<MqPayload *>(obj->payload);
  unsigned prio = 0;
  size_t done = 0;
  int64_t deadline = (nonblock || mq->nonblock) ? -1 : 0;
  // mq_receive_impl needs an fd; call the shared body via a
  // temporary lookup is wasteful -- the payload carries everything.
  int rc = mq_receive_payload(mq, static_cast<char *>(buf), count, &prio,
                              deadline, &done);
  if (rc != 0) {
    *error = rc;
    return -1;
  }
  return static_cast<int64_t>(done);
}
int64_t mq_write(Object *obj, const void *buf, size_t count, int nonblock,
                 int *error) {
  auto *mq = static_cast<MqPayload *>(obj->payload);
  int rc = mq_send_payload(mq, static_cast<const char *>(buf), count, 0,
                           (nonblock || mq->nonblock) ? -1 : 0);
  if (rc != 0) {
    *error = rc;
    return -1;
  }
  return static_cast<int64_t>(count);
}

} // namespace

namespace {
// Shared mq bodies (also used by the fd read/write hooks above).
int mq_send_payload(MqPayload *mq, const char *msg, size_t len,
                    unsigned prio, int64_t deadline_ns) {
  for (;;) {
    HANDLE mutex = named_mutex(mq->name);
    mutex_lock(mutex);
    MqQueue *queue = nullptr;
    int rc = mq_load(mq->path, &queue);
    if (rc != 0) {
      mutex_unlock(mutex);
      if (mutex != nullptr)
        ::CloseHandle(mutex);
      return rc;
    }
    if (static_cast<long>(len) > queue->msgsize) {
      mq_free_queue(queue);
      mutex_unlock(mutex);
      if (mutex != nullptr)
        ::CloseHandle(mutex);
      return EMSGSIZE;
    }
    bool was_empty = queue->count == 0;
    if (queue->count < queue->maxmsg) {
      auto *record = static_cast<MqRecord *>(heap_alloc(sizeof(MqRecord)));
      if (record == nullptr) {
        mq_free_queue(queue);
        mutex_unlock(mutex);
        if (mutex != nullptr)
          ::CloseHandle(mutex);
        return ENOMEM;
      }
      *record = MqRecord{};
      record->prio = prio;
      record->seq = queue->next_seq++;
      record->len = len;
      record->data =
          static_cast<unsigned char *>(heap_alloc(len > 0 ? len : 1));
      if (record->data != nullptr)
        mem_copy(record->data, msg, len);
      MqRecord **link = &queue->records;
      while (*link != nullptr &&
             ((*link)->prio > prio ||
              ((*link)->prio == prio && (*link)->seq < record->seq)))
        link = &(*link)->next;
      record->next = *link;
      *link = record;
      ++queue->count;
      rc = mq_store(mq->path, queue);
      mq_free_queue(queue);
      mutex_unlock(mutex);
      if (mutex != nullptr)
        ::CloseHandle(mutex);
      if (rc == 0 && was_empty) {
        for (auto *slot : mq_notify_registry)
          if (slot != nullptr && str_eq(slot->name, mq->name) &&
              slot->notify_kind != 0) {
            int kind = slot->notify_kind;
            int sig = slot->notify_sig;
            void (*fn)(void *) = slot->notify_fn;
            void *arg = slot->notify_arg;
            slot->notify_kind = 0; // one-shot, as POSIX
            notify_sigev(kind, sig, fn, arg);
          }
      }
      return rc;
    }
    mq_free_queue(queue);
    mutex_unlock(mutex);
    if (mutex != nullptr)
      ::CloseHandle(mutex);
    if (deadline_ns < 0)
      return EAGAIN;
    if (deadline_ns > 0 && realtime_ns() >= deadline_ns)
      return ETIMEDOUT;
    checkpoint();
    ::Sleep(2);
  }
}

int mq_receive_payload(MqPayload *mq, char *msg, size_t len, unsigned *prio,
                       int64_t deadline_ns, size_t *done) {
  for (;;) {
    HANDLE mutex = named_mutex(mq->name);
    mutex_lock(mutex);
    MqQueue *queue = nullptr;
    int rc = mq_load(mq->path, &queue);
    if (rc != 0) {
      mutex_unlock(mutex);
      if (mutex != nullptr)
        ::CloseHandle(mutex);
      return rc;
    }
    if (static_cast<long>(len) < queue->msgsize) {
      mq_free_queue(queue);
      mutex_unlock(mutex);
      if (mutex != nullptr)
        ::CloseHandle(mutex);
      return EMSGSIZE;
    }
    if (queue->records != nullptr) {
      MqRecord *record = queue->records;
      queue->records = record->next;
      --queue->count;
      mem_copy(msg, record->data, record->len);
      *done = record->len;
      if (prio != nullptr)
        *prio = record->prio;
      heap_free(record->data);
      heap_free(record);
      rc = mq_store(mq->path, queue);
      mq_free_queue(queue);
      mutex_unlock(mutex);
      if (mutex != nullptr)
        ::CloseHandle(mutex);
      return rc;
    }
    mq_free_queue(queue);
    mutex_unlock(mutex);
    if (mutex != nullptr)
      ::CloseHandle(mutex);
    if (deadline_ns < 0)
      return EAGAIN;
    if (deadline_ns > 0 && realtime_ns() >= deadline_ns)
      return ETIMEDOUT;
    checkpoint();
    ::Sleep(2);
  }
}

} // namespace

int mq_open_impl(const char *name, int oflag, uint32_t mode,
                 const MqAttr *attr) {
  checkpoint();
  (void)mode;
  char *sanitised = mq_sanitise(name);
  if (sanitised == nullptr)
    return -EINVAL;
  char *leaf = str_cat3("mq-", sanitised, "");
  char *path = leaf != nullptr ? temp_file_path(leaf) : nullptr;
  heap_free(leaf);
  if (path == nullptr) {
    heap_free(sanitised);
    return -ENOMEM;
  }
  constexpr int O_CREAT_V2 = 0x40;
  constexpr int O_EXCL_V2 = 0x80;
  bool exists = file_exists(path);
  if (!exists && (oflag & O_CREAT_V2) == 0) {
    heap_free(sanitised);
    heap_free(path);
    return -ENOENT;
  }
  if (exists && (oflag & O_CREAT_V2) != 0 && (oflag & O_EXCL_V2) != 0) {
    heap_free(sanitised);
    heap_free(path);
    return -EEXIST;
  }
  if (!exists) {
    MqQueue queue{};
    queue.maxmsg = attr != nullptr && attr->mq_maxmsg > 0 ? attr->mq_maxmsg
                                                          : 10;
    queue.msgsize = attr != nullptr && attr->mq_msgsize > 0
                        ? attr->mq_msgsize
                        : 8192;
    if (queue.maxmsg > MQ_MAXMSG_CAP || queue.msgsize > MQ_MSGSIZE_CAP) {
      heap_free(sanitised);
      heap_free(path);
      return -EINVAL;
    }
    HANDLE mutex = named_mutex(sanitised);
    mutex_lock(mutex);
    int rc = mq_store(path, &queue);
    mutex_unlock(mutex);
    if (mutex != nullptr)
      ::CloseHandle(mutex);
    if (rc != 0) {
      heap_free(sanitised);
      heap_free(path);
      return -rc;
    }
  }
  auto *mq = static_cast<MqPayload *>(heap_alloc(sizeof(MqPayload)));
  if (mq == nullptr) {
    heap_free(sanitised);
    heap_free(path);
    return -ENOMEM;
  }
  *mq = MqPayload{};
  mq->name = sanitised;
  mq->path = path;
  mq->nonblock = (oflag & O_NONBLOCK_V) != 0;
  auto *obj = static_cast<Object *>(heap_alloc(sizeof(Object)));
  if (obj == nullptr) {
    mq_destroy(mq);
    return -ENOMEM;
  }
  *obj = Object{};
  obj->tag = ext_shim::TAG_MQUEUE;
  obj->nonblock = mq->nonblock;
  obj->payload = mq;
  obj->destroy = mq_destroy;
  obj->read = mq_read;
  obj->write = mq_write;
  obj->ready = mq_ready;
  int flags = (oflag & (O_CLOEXEC_V | O_NONBLOCK_V)) | O_RDWR_V;
  return alloc_object_fd(obj, flags, true, true, nullptr);
}

int mq_close_impl(int fd) { return fd_close(fd); }

int mq_unlink_impl(const char *name) {
  checkpoint();
  char *sanitised = mq_sanitise(name);
  if (sanitised == nullptr)
    return EINVAL;
  char *leaf = str_cat3("mq-", sanitised, "");
  char *path = leaf != nullptr ? temp_file_path(leaf) : nullptr;
  heap_free(leaf);
  heap_free(sanitised);
  if (path == nullptr)
    return ENOMEM;
  int error = 0;
  char *resolved = resolve_path(path, &error);
  heap_free(path);
  if (resolved == nullptr)
    return error;
  int rc = unlink_resolved(resolved);
  heap_free(resolved);
  return rc;
}

int mq_send_impl(int fd, const char *msg, size_t len, unsigned prio,
                 int64_t deadline_ns) {
  checkpoint();
  MqPayload *mq = mq_of_fd(fd);
  if (mq == nullptr)
    return fd_is_open(fd) ? EBADF : EBADF;
  if (deadline_ns == 0 && mq->nonblock)
    deadline_ns = -1;
  return mq_send_payload(mq, msg, len, prio, deadline_ns);
}
int mq_receive_impl(int fd, char *msg, size_t len, unsigned *prio,
                    int64_t deadline_ns, size_t *done) {
  checkpoint();
  MqPayload *mq = mq_of_fd(fd);
  if (mq == nullptr)
    return EBADF;
  if (deadline_ns == 0 && mq->nonblock)
    deadline_ns = -1;
  return mq_receive_payload(mq, msg, len, prio, deadline_ns, done);
}
int mq_getattr_impl(int fd, MqAttr *attr) {
  MqPayload *mq = mq_of_fd(fd);
  if (mq == nullptr || attr == nullptr)
    return EBADF;
  HANDLE mutex = named_mutex(mq->name);
  mutex_lock(mutex);
  MqQueue *queue = nullptr;
  int rc = mq_load(mq->path, &queue);
  if (rc == 0) {
    attr->mq_flags = mq->nonblock ? O_NONBLOCK_V : 0;
    attr->mq_maxmsg = queue->maxmsg;
    attr->mq_msgsize = queue->msgsize;
    attr->mq_curmsgs = queue->count;
    mq_free_queue(queue);
  }
  mutex_unlock(mutex);
  if (mutex != nullptr)
    ::CloseHandle(mutex);
  return rc;
}
int mq_setattr_impl(int fd, const MqAttr *newattr, MqAttr *oldattr) {
  MqPayload *mq = mq_of_fd(fd);
  if (mq == nullptr)
    return EBADF;
  if (oldattr != nullptr) {
    int rc = mq_getattr_impl(fd, oldattr);
    if (rc != 0)
      return rc;
  }
  if (newattr != nullptr)
    mq->nonblock = (newattr->mq_flags & O_NONBLOCK_V) != 0;
  return 0;
}
int mq_notify_impl(int fd, int kind, int sig, void (*fn)(void *), void *arg) {
  MqPayload *mq = mq_of_fd(fd);
  if (mq == nullptr)
    return EBADF;
  mq->notify_kind = kind;
  mq->notify_sig = sig;
  mq->notify_fn = fn;
  mq->notify_arg = arg;
  bool registered = false;
  for (auto &slot : mq_notify_registry) {
    if (slot == mq)
      registered = true;
  }
  if (!registered) {
    for (auto &slot : mq_notify_registry)
      if (slot == nullptr) {
        slot = mq;
        break;
      }
  }
  return 0;
}

// --- aio -----------------------------------------------------------------------

namespace {

struct AioState {
  AioCbView cb{};
  volatile int32_t status = EINPROGRESS;
  int64_t result = -1;
  volatile int32_t cancelled = 0;
  volatile int32_t running = 0;
  int op = 0; // 0 read, 1 write, 2 fsync, 3 fdatasync
  AioState *next = nullptr;
};
AioState *aio_queue_head = nullptr;
AioState *aio_queue_tail = nullptr;
CRITICAL_SECTION aio_lock;
volatile int32_t aio_lock_state = 0;
volatile int32_t aio_pool_started = 0;

void lock_aio() {
  if (aio_lock_state != 2) {
    if (::InterlockedCompareExchange(&aio_lock_state, 1, 0) == 0) {
      ::InitializeCriticalSection(&aio_lock);
      ::InterlockedExchange(&aio_lock_state, 2);
    } else {
      while (aio_lock_state != 2)
        ::Sleep(1);
    }
  }
  ::EnterCriticalSection(&aio_lock);
}
void unlock_aio() { ::LeaveCriticalSection(&aio_lock); }

void aio_execute(AioState *state) {
  if (state->cancelled != 0) {
    state->result = -1;
    ::InterlockedExchange(&state->status, ECANCELED);
    return;
  }
  ::InterlockedExchange(&state->running, 1);
  IoResult r{0, 0};
  if (state->op == 0) {
    r = fd_pread(state->cb.fd, const_cast<void *>(state->cb.buf),
                 state->cb.nbytes, state->cb.offset);
  } else if (state->op == 1) {
    r = fd_pwrite(state->cb.fd, const_cast<const void *>(state->cb.buf),
                  state->cb.nbytes, state->cb.offset);
  } else {
    int rc = fsync_fd(state->cb.fd);
    r = {0, rc};
  }
  ::InterlockedExchange(&state->running, 0);
  if (r.error != 0) {
    state->result = -1;
    ::InterlockedExchange(&state->status, r.error);
  } else {
    state->result = static_cast<int64_t>(r.value);
    ::InterlockedExchange(&state->status, 0);
  }
  notify_sigev(state->cb.sigev_kind, state->cb.sigev_sig,
               state->cb.sigev_fn, state->cb.sigev_arg);
}

DWORD aio_worker(void *) {
  for (;;) {
    lock_aio();
    AioState *state = aio_queue_head;
    if (state != nullptr) {
      aio_queue_head = state->next;
      if (aio_queue_head == nullptr)
        aio_queue_tail = nullptr;
      state->next = nullptr;
    }
    unlock_aio();
    if (state == nullptr) {
      ::Sleep(2);
      continue;
    }
    aio_execute(state);
  }
}

int aio_submit(AioCbView *cb, int op) {
  checkpoint();
  if (cb == nullptr || !fd_is_open(cb->fd))
    return EBADF;
  if (aio_pool_started == 0 &&
      ::InterlockedCompareExchange(&aio_pool_started, 1, 0) == 0) {
    for (int i = 0; i < 4; ++i)
      spawn_thread(aio_worker, nullptr, 128 * 1024);
  }
  auto *state = static_cast<AioState *>(heap_alloc(sizeof(AioState)));
  if (state == nullptr)
    return ENOMEM;
  *state = AioState{};
  state->cb = *cb;
  state->op = op;
  cb->state = state;
  lock_aio();
  if (aio_queue_tail != nullptr)
    aio_queue_tail->next = state;
  else
    aio_queue_head = state;
  aio_queue_tail = state;
  unlock_aio();
  return 0;
}

AioState *aio_state_of(AioCbView *cb) {
  return cb != nullptr ? static_cast<AioState *>(cb->state) : nullptr;
}

} // namespace

int aio_read_impl(AioCbView *cb) { return aio_submit(cb, 0); }
int aio_write_impl(AioCbView *cb) { return aio_submit(cb, 1); }
int aio_fsync_impl(int op, AioCbView *cb) {
  // O_SYNC=0x101000-ish / O_DSYNC; both map to fsync_fd here.
  (void)op;
  return aio_submit(cb, 2);
}
int aio_error_impl(AioCbView *cb) {
  AioState *state = aio_state_of(cb);
  if (state == nullptr)
    return EINVAL;
  return state->status;
}
int aio_return_impl(AioCbView *cb, int64_t *result) {
  AioState *state = aio_state_of(cb);
  if (state == nullptr)
    return EINVAL;
  if (state->status == EINPROGRESS)
    return EINPROGRESS;
  *result = state->result;
  cb->state = nullptr;
  heap_free(state);
  return 0;
}
int aio_cancel_impl(int fd, AioCbView *cb) {
  constexpr int AIO_CANCELED_V = 0;
  constexpr int AIO_NOTCANCELED_V = 1;
  constexpr int AIO_ALLDONE_V = 2;
  if (cb != nullptr) {
    AioState *state = aio_state_of(cb);
    if (state == nullptr)
      return EINVAL;
    if (state->status != EINPROGRESS)
      return AIO_ALLDONE_V;
    if (state->running != 0)
      return AIO_NOTCANCELED_V;
    ::InterlockedExchange(&state->cancelled, 1);
    return AIO_CANCELED_V;
  }
  // Cancel everything queued for fd.
  lock_aio();
  bool any = false, any_running = false;
  for (AioState *state = aio_queue_head; state != nullptr;
       state = state->next) {
    if (state->cb.fd != fd)
      continue;
    any = true;
    if (state->running != 0)
      any_running = true;
    else
      ::InterlockedExchange(&state->cancelled, 1);
  }
  unlock_aio();
  if (!any)
    return AIO_ALLDONE_V;
  return any_running ? AIO_NOTCANCELED_V : AIO_CANCELED_V;
}
int aio_suspend_impl(AioCbView *const *list, int n, int64_t timeout_ns,
                     bool has_timeout) {
  checkpoint();
  // timeout_ns is the caller's relative timespec (POSIX
  // aio_suspend), not an absolute monotonic deadline: comparing
  // monotonic_ns() against it directly expires instantly once
  // uptime exceeds the timeout (measured: EAGAIN with the read
  // still queued, rbuf empty).  Anchor it here, like kevent.
  int64_t deadline_ns = monotonic_ns() + timeout_ns;
  for (;;) {
    bool all_done = true;
    for (int i = 0; i < n; ++i) {
      if (list[i] == nullptr)
        continue;
      AioState *state = aio_state_of(list[i]);
      if (state != nullptr && state->status == EINPROGRESS)
        all_done = false;
    }
    if (all_done)
      return 0;
    if (has_timeout && monotonic_ns() >= deadline_ns)
      return EAGAIN;
    ::Sleep(2);
  }
}
int lio_listio_impl(int mode, AioCbView *const *list, int n, int sigev_kind,
                    int sigev_sig, void (*sigev_fn)(void *), void *sigev_arg) {
  checkpoint();
  constexpr int LIO_WAIT_V = 0;
  constexpr int LIO_NOP_V = 2;
  int rc = 0;
  for (int i = 0; i < n; ++i) {
    if (list[i] == nullptr || list[i]->lio_opcode == LIO_NOP_V)
      continue;
    int op = list[i]->lio_opcode == 0 ? 0 : 1; // LIO_READ/LIO_WRITE
    int one = aio_submit(list[i], op);
    if (one != 0)
      rc = one;
  }
  if (mode == LIO_WAIT_V) {
    aio_suspend_impl(list, n, 0, false);
    for (int i = 0; i < n; ++i) {
      if (list[i] == nullptr)
        continue;
      AioState *state = aio_state_of(list[i]);
      if (state != nullptr && state->status != 0 && rc == 0)
        rc = EIO;
    }
  } else {
    // LIO_NOWAIT completion notification via a watcher thread.
    struct Watch {
      AioCbView **list;
      int n;
      int kind;
      int sig;
      void (*fn)(void *);
      void *arg;
    };
    auto *watch = static_cast<Watch *>(heap_alloc(sizeof(Watch)));
    if (watch != nullptr) {
      watch->list = const_cast<AioCbView **>(list);
      watch->n = n;
      watch->kind = sigev_kind;
      watch->sig = sigev_sig;
      watch->fn = sigev_fn;
      watch->arg = sigev_arg;
      auto trampoline = [](void *param) -> DWORD {
        auto *w = static_cast<Watch *>(param);
        aio_suspend_impl(w->list, w->n, 0, false);
        notify_sigev(w->kind, w->sig, w->fn, w->arg);
        heap_free(w);
        return 0;
      };
      if (!spawn_thread(trampoline, watch, 64 * 1024))
        heap_free(watch);
    }
  }
  return rc;
}

} // namespace posix2
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
