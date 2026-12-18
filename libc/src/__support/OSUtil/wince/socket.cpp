//===-- WinCE socket layer over ws2.dll -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L5 (design/libc-migration.md, design/socket.md): ported
// from libc-min/src/socket.c, semantics unchanged except where
// noted.  Device entry points (ordinals in api.h, ws2.def):
// WSAStartup @38, WSACleanup @8, WSAGetLastError @17, socket @82,
// closesocket @49, bind @48, listen @71, accept @47, connect @50,
// send @77, recv @74, sendto @78, recvfrom @75, shutdown @81,
// setsockopt @80, getsockopt @63, getsockname @62, getpeername
// @57, select @76, ioctlsocket @70, getaddrinfo @52,
// freeaddrinfo @51, getnameinfo @56, gethostname @55.  Absent
// from the device and implemented here or in generic code:
// inet_pton/inet_ntop (src/__support/net + arpa/inet entrypoints),
// poll/ppoll, gai_strerror, socketpair, pipe.
//
// Design choices worth knowing:
//  - WSAStartup runs lazily, once, on the first socket call
//    (InterlockedCompareExchange state machine; concurrent first
//    callers spin).  WSACleanup runs from __wince_libc_fini through
//    the weak __wince_socket_fini hook, after the fd table has
//    closed every socket.
//  - AF_/SOCK_/SO_/MSG_ values are the Winsock ones, so options
//    pass through; the exceptions (SO_RCVTIMEO/SO_SNDTIMEO,
//    SO_LINGER, SO_ERROR, MSG_DONTWAIT, MSG_NOSIGNAL,
//    MSG_WAITALL) are translated here.  The timeouts are not just
//    translated: CE ws2 does not implement SO_RCVTIMEO/
//    SO_SNDTIMEO at all (QEMU-measured 2026-12-12: setsockopt
//    returns WSAENOPROTOOPT), so they are stored per socket here
//    and enforced with a ws2 select wait before the blocking
//    recv/send/read/write/accept call.  Expiry reports EAGAIN.
//  - sockaddr_in/sockaddr_in6 are byte-identical to the device
//    layout and pass through.  The device addrinfo layout is not
//    (ai_canonname/ai_addr order), so getaddrinfo translates into
//    its own allocation.  The device timeval is two 32-bit longs
//    while the public one has a 64-bit tv_sec, so select converts
//    (libc-min passed the public struct through, which made the
//    device read tv_usec from the high word of tv_sec --
//    sub-second timeouts effectively became zero; fixed here).
//  - WSA error codes translate to errno; send/write to a reset
//    connection report EPIPE, as POSIX code expects.
//  - getaddrinfo answers numeric nodes, "localhost" and NULL
//    nodes locally, so loopback works with no DNS configured
//    (QEMU); other names go to the device resolver.  getnameinfo
//    falls back to numeric formatting when the device lookup
//    fails.
//  - AF_UNIX is synthesised over loopback TCP/UDP: bind writes
//    a marker file recording the loopback port (abstract names
//    use a temp-dir marker), connect reads it, so pathname and
//    abstract sockets work across processes.  stat reports
//    S_IFSOCK for the marker.  Ancillary data: SCM_RIGHTS works
//    between same-process peers (socketpair, or AF_UNIX where
//    both ends are in this process) via an fd queue; across
//    processes it goes through the broker in complete.cpp
//    (descriptor-kind descriptions + transfer file + named
//    event), for connected AF_UNIX sockets.  SCM_CREDENTIALS/
//    SO_PASSCRED report the synthetic pid and the virtual
//    uid/gid (complete.cpp identity).  No SIGPIPE, no signal
//    interruption (EINTR never
//    happens), select() does not update its timeout.
//
// QEMU-measured 2026-12-12 (socket-run artifact 11, libc-min):
// WSAStartup, socket() and gethostname work; SO_RCVTIMEO returns
// WSAENOPROTOOPT (see above).  Loopback bind/listen/connect/
// accept, UDP, select/poll and the rest are what the L5 sample
// (wince-smoke/libc_l5_llvm.c) measures; see design/socket.md.
//
//===----------------------------------------------------------------------===//

#include "hdr/types/struct_cmsghdr.h"
#include "src/__support/OSUtil/wince/socket.h"

#include "hdr/errno_macros.h"
#include "hdr/inet-address-macros.h"
#include "hdr/netdb_macros.h"
#include "hdr/netinet_in_macros.h"
#include "hdr/poll_macros.h"
#include "hdr/sys_select_macros.h"
#include "hdr/sys_socket_macros.h"
#include "hdr/types/struct_in6_addr.h"
#include "hdr/types/struct_in_addr.h"
#include "hdr/types/struct_iovec.h"
#include "hdr/types/struct_linger.h"
#include "hdr/types/struct_sockaddr_in.h"
#include "hdr/types/struct_sockaddr_in6.h"
#include "src/__support/CPP/span.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/errno.h"
#include "src/__support/OSUtil/wince/complete.h"
#include "src/__support/OSUtil/wince/contracts.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/OSUtil/wince/process.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/net/address.h"
#include "src/string/memory_utils/inline_memcpy.h"

#include <stddef.h>
#include <stdint.h>

// The public h_errno object (src/netdb/wince/h_errno.cpp); kept
// in its own entrypoint object so referencing h_errno alone does
// not pull this layer (or ws2) into a program.
extern "C" int h_errno;

// Weak hook into ext.cpp for FdKind::EXT readiness in
// select/poll: want/ready masks are 1=read, 2=write, 4=except.
extern "C" __attribute__((weak)) int __wince_ext_ready_fd(int fd,
                                                          int want_mask);
// Virtual-console readiness (complete.cpp), weak like the rest.
extern "C" __attribute__((weak)) int __wince_console_ready_fd(int fd,
                                                              int want);
// UTS hostname state (posix2_mount_ns.cpp) and the ext fallback
// sethostname storage (ext.cpp), weak like the rest: when either
// reports a name, gethostname returns it instead of asking ws2,
// so sethostname/unshare(CLONE_NEWUTS) are visible here too.
extern "C" __attribute__((weak)) const char *__wince_posix2_hostname(void);
extern "C" __attribute__((weak)) const char *__wince_ext_hostname(void);

namespace LIBC_NAMESPACE_DECL {
namespace wince {

static size_t str_len(const char *s) {
  size_t n = 0;
  while (s[n] != '\0')
    ++n;
  return n;
}
static bool str_eq(const char *a, const char *b) {
  size_t i = 0;
  while (a[i] != '\0' && a[i] == b[i])
    ++i;
  return a[i] == b[i];
}
static char *str_copy(char *dst, const char *src) {
  size_t n = str_len(src);
  inline_memcpy(dst, src, n + 1);
  return dst;
}
static char *str_dup(const char *s) {
  size_t n = str_len(s);
  auto *out = static_cast<char *>(heap_alloc(n + 1));
  if (out != nullptr)
    inline_memcpy(out, s, n + 1);
  return out;
}
static void mem_set(void *dst, int value, size_t count) {
  auto *p = static_cast<unsigned char *>(dst);
  for (size_t i = 0; i < count; ++i)
    p[i] = static_cast<unsigned char>(value);
}
static void *calloc_zero(size_t size) {
  void *p = heap_alloc(size);
  if (p != nullptr)
    mem_set(p, 0, size);
  return p;
}
static uint16_t bswap16(uint16_t v) { return __builtin_bswap16(v); }
static uint32_t bswap32(uint32_t v) { return __builtin_bswap32(v); }

// inet_ntop equivalent for internal use (the public entrypoint
// is generic; the OS layer does not call entrypoints).
static bool format_addr(int af, const void *src, char *dst, size_t size) {
  if (af == AF_INET)
    return net::ipv4_to_str(*static_cast<const struct in_addr *>(src),
                            cpp::span<char>(dst, size));
  if (af == AF_INET6)
    return net::ipv6_to_str(*static_cast<const struct in6_addr *>(src),
                            cpp::span<char>(dst, size));
  return false;
}

// Append a decimal/hex number at *w, keeping room for the NUL;
// 0 when it fits.  (getnameinfo service formatting.)
static int append_uint(char **w, char *end, unsigned val, int hex) {
  char tmp[16];
  int n = 0;
  if (val == 0)
    tmp[n++] = '0';
  char rev[16];
  int r = 0;
  while (val != 0) {
    unsigned d = hex ? (val & 0xF) : (val % 10);
    rev[r++] = static_cast<char>(d < 10 ? '0' + static_cast<int>(d)
                                        : 'a' + static_cast<int>(d) - 10);
    val = hex ? (val >> 4) : (val / 10);
  }
  while (r > 0)
    tmp[n++] = rev[--r];
  tmp[n] = '\0';
  size_t len = str_len(tmp);
  if (static_cast<size_t>(end - *w) < len + 1)
    return -1;
  inline_memcpy(*w, tmp, len);
  *w += len;
  **w = '\0';
  return 0;
}

static int ws_init_error;         /* WSA code when ws_state == 3 */

static volatile int32_t ws_state; /* 0=uninit 1=initing 2=ready 3=failed */


static int ensure_ws(void) {
  for (;;) {
    int32_t state = ws_state;
    if (state == 2)
      return 0;
    if (state == 3) {
      libc_errno = errno_from_wsa(ws_init_error);
      return -1;
    }
    if (state == 0 &&
        InterlockedCompareExchange(&ws_state, 1, 0) == 0) {
      WINCE_WSADATA data;
      int rc = __wince_ws2_WSAStartup(0x0202, &data); /* Winsock 2.2 */
      if (rc != 0)
        rc = __wince_ws2_WSAStartup(0x0101, &data); /* fall back to 1.1 */
      ws_init_error = rc;
      InterlockedExchange(&ws_state, rc == 0 ? 2 : 3);
      if (rc != 0) {
        libc_errno = errno_from_wsa(rc);
        return -1;
      }
      return 0;
    }
    Sleep(1); /* another thread is initialising */
  }
}

void socket_hook_fini() {
  if (ws_state == 2) {
    __wince_ws2_WSACleanup();
    InterlockedExchange(&ws_state, 0);
  }
}

/* --- WSA error -> libc_errno -------------------------------------------- */


static int fail_wsa(void) {
  libc_errno = errno_from_wsa(__wince_ws2_WSAGetLastError());
  return -1;
}

/* Validate fd is a socket and fetch the SOCKET.  Does not start
 * Winsock: an existing socket implies it is already up. */
static int sock_of(int fd, WINCE_SOCKET *out) {
  auto sock = fd_socket(fd);
  if (!sock.has_value()) {
    libc_errno = sock.error();
    return -1;
  }
  *out = static_cast<WINCE_SOCKET>(sock.value());
  return 0;
}

static int alloc_socket_fd(WINCE_SOCKET s, int nonblock) {
  auto fd = fd_alloc_socket(s, nonblock != 0);
  if (!fd.has_value()) {
    libc_errno = fd.error();
    return -1;
  }
  return fd.value();
}

[[maybe_unused]] constexpr int SOCK_STATE_MAX = 1024;
struct ScmBatch {
  int fds[16];
  int count = 0;
  bool has_cred = false;
  int cred_pid = 0;
  uint32_t cred_uid = 0;
  uint32_t cred_gid = 0;
  ScmBatch *next = nullptr;
};
struct sock_state {
  WINCE_SOCKET sock; /* WINCE_INVALID_SOCKET = free slot */
  uint32_t rcv_ms;   /* 0 = wait forever */
  uint32_t snd_ms;
  int nonblock;
  // AF_UNIX synthesis + ancillary data.
  int family; // AF_INET/AF_INET6/AF_UNIX once known
  int type;
  char *bound_path;  // sun_path as given (abstract: name)
  char *peer_path;
  char *marker_path; // resolved marker file, when bound
  bool abstract_name;
  bool connected;
  bool passcred;
  WINCE_SOCKET peer_sock; // same-process peer, INVALID when none
  // Pipe-proxy base when one end of this AF_UNIX connection
  // was inherited by a spawned child (process.cpp proxy):
  // ancillary data then brokers over this key, because the
  // child end is a pipe-file fd that cannot claim the
  // same-process queue.  Set on both ends' states.
  char *proxy_base;
  ScmBatch *scm_head;
  ScmBatch *scm_tail;
};
static struct sock_state sock_states[SOCK_STATE_MAX];
static volatile int32_t sock_states_lock;
static int sock_states_ready;

static void sock_states_acquire(void) {
  while (InterlockedCompareExchange(&sock_states_lock, 1, 0) != 0)
    Sleep(0);
  if (!sock_states_ready) {
    for (int i = 0; i < SOCK_STATE_MAX; ++i)
      sock_states[i].sock = WINCE_INVALID_SOCKET;
    sock_states_ready = 1;
  }
}

static void sock_states_release(void) {
  InterlockedExchange(&sock_states_lock, 0);
}

/* Caller holds the lock.  nullptr when the table is full (timeouts
 * then silently do not apply; the fd table bounds live sockets to
 * the same count, so this only happens if entries leak). */
static struct sock_state *sock_state_of(WINCE_SOCKET s, int create) {
  struct sock_state *free_slot = nullptr;
  for (int i = 0; i < SOCK_STATE_MAX; ++i) {
    if (sock_states[i].sock == s)
      return &sock_states[i];
    if (sock_states[i].sock == WINCE_INVALID_SOCKET && free_slot == nullptr)
      free_slot = &sock_states[i];
  }
  if (!create || free_slot == nullptr)
    return nullptr;
  __builtin_memset(free_slot, 0, sizeof(*free_slot));
  free_slot->peer_sock = WINCE_INVALID_SOCKET;
  free_slot->sock = s;
  return free_slot;
}

static void sock_state_forget(WINCE_SOCKET s) {
  char *abstract_marker = nullptr;
  ScmBatch *queue = nullptr;
  sock_states_acquire();
  struct sock_state *st = sock_state_of(s, 0);
  if (st != nullptr) {
    if (st->abstract_name && st->marker_path != nullptr)
      abstract_marker = st->marker_path;
    else
      heap_free(st->marker_path);
    heap_free(st->bound_path);
    heap_free(st->peer_path);
    heap_free(st->proxy_base);
    queue = st->scm_head;
    // Unpair the same-process peer.
    if (st->peer_sock != WINCE_INVALID_SOCKET) {
      struct sock_state *peer = sock_state_of(st->peer_sock, 0);
      if (peer != nullptr && peer->peer_sock == s)
        peer->peer_sock = WINCE_INVALID_SOCKET;
    }
    *st = sock_state{};
    st->sock = WINCE_INVALID_SOCKET;
  }
  sock_states_release();
  // Abstract sockets vanish on close; pathname markers stay
  // until unlink, as on Linux.
  if (abstract_marker != nullptr) {
    unlink_resolved(abstract_marker);
    heap_free(abstract_marker);
  }
  while (queue != nullptr) {
    ScmBatch *next = queue->next;
    for (int i = 0; i < queue->count; ++i)
      fd_close(queue->fds[i]);
    heap_free(queue);
    queue = next;
  }
}

static void sock_state_set_nonblock(WINCE_SOCKET s, int nonblock) {
  sock_states_acquire();
  struct sock_state *st = sock_state_of(s, nonblock);
  if (st != nullptr)
    st->nonblock = nonblock;
  sock_states_release();
}

/* Wait until s is readable (for_write == 0) or writable, bounded
 * by the stored timeout.  0 = proceed with the device call (also
 * when no timeout applies); -1 with libc_errno set (EAGAIN on expiry). */
static int wait_sock_ready(WINCE_SOCKET s, int for_write) {
  sock_states_acquire();
  struct sock_state *st = sock_state_of(s, 0);
  uint32_t ms = st == nullptr ? 0 : (for_write ? st->snd_ms : st->rcv_ms);
  int nonblock = st == nullptr ? 0 : st->nonblock;
  sock_states_release();
  if (ms == 0 || nonblock)
    return 0;
  WINCE_FD_SET set;
  set.fd_count = 1;
  set.fd_array[0] = s;
  WINCE_TIMEVAL tv;
  tv.tv_sec = static_cast<int32_t>(ms / 1000);
  tv.tv_usec = static_cast<int32_t>(ms % 1000) * 1000;
  int rc = __wince_ws2_select(0, for_write ? nullptr : &set,
                              for_write ? &set : nullptr, nullptr, &tv);
  if (rc == WINCE_SOCKET_ERROR)
    return fail_wsa();
  if (rc == 0) {
    libc_errno = EAGAIN; /* timeout expiry, Linux/BSD semantics */
    return -1;
  }
  return 0;
}

static int check_addr(const struct sockaddr *addr, socklen_t len) {
  if (addr == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  if (len < sizeof(sa_family_t)) {
    libc_errno = EINVAL;
    return -1;
  }
  switch (addr->sa_family) {
  case AF_UNIX:
    return 0;
  case AF_INET:
    if (len < sizeof(struct sockaddr_in)) {
      libc_errno = EINVAL;
      return -1;
    }
    return 0;
  case AF_INET6:
    if (len < sizeof(struct sockaddr_in6)) {
      libc_errno = EINVAL;
      return -1;
    }
    return 0;
  default:
    libc_errno = EAFNOSUPPORT;
    return -1;
  }
}

static int set_nonblock_sock(WINCE_SOCKET s, int nonblock) {
  unsigned long arg = nonblock ? 1 : 0;
  if (__wince_ws2_ioctlsocket(s, (long)WINCE_FIONBIO, &arg) ==
      WINCE_SOCKET_ERROR)
    return fail_wsa();
  sock_state_set_nonblock(s, nonblock);
  return 0;
}

/* Weak-hook target for fcntl(F_SETFL, O_NONBLOCK) in fd.cpp.
 * Returns 0 or an errno value (the fd layer's convention). */
int socket_hook_set_nonblock(WINCE_SOCKET sock, int nonblock) {
  return set_nonblock_sock(sock, nonblock) == 0 ? 0 : libc_errno;
}

/* Weak-hook target for ioctl(FIONREAD).  0 or an errno value. */
int socket_hook_fionread(WINCE_SOCKET sock, int *bytes_out) {
  unsigned long arg = 0;
  if (__wince_ws2_ioctlsocket(sock, (long)WINCE_FIONREAD, &arg) ==
      WINCE_SOCKET_ERROR) {
    fail_wsa();
    return libc_errno;
  }
  *bytes_out = (int)arg;
  return 0;
}

/* --- byte order (host is little-endian) ---------------------------- */

/* --- AF_UNIX synthesis over loopback ------------------------------- */

struct sockaddr_un_mini {
  sa_family_t sun_family;
  char sun_path[108];
};

// Extract sun_path: returns length of the name (abstract names
// exclude the leading NUL), sets *abstract.  -1 on bad input.
static int unix_name(const struct sockaddr *addr, socklen_t len,
                     char *out, size_t cap, bool *abstract) {
  if (len < sizeof(sa_family_t)) {
    libc_errno = EINVAL;
    return -1;
  }
  const auto *un = reinterpret_cast<const sockaddr_un_mini *>(addr);
  size_t avail = len - sizeof(sa_family_t);
  if (avail > sizeof(un->sun_path))
    avail = sizeof(un->sun_path);
  *abstract = avail > 0 && un->sun_path[0] == '\0';
  const char *src = un->sun_path + (*abstract ? 1 : 0);
  size_t max = avail - (*abstract ? 1 : 0);
  size_t n = 0;
  while (n < max && src[n] != '\0')
    ++n;
  if (n == 0 || n + 1 > cap) {
    libc_errno = EINVAL;
    return -1;
  }
  inline_memcpy(out, src, n);
  out[n] = '\0';
  return static_cast<int>(n);
}

static uint32_t unix_hash(const char *s) {
  uint32_t h = 2166136261u;
  for (const char *p = s; *p != '\0'; ++p)
    h = (h ^ static_cast<unsigned char>(*p)) * 16777619u;
  return h;
}

// Marker file for a unix name, as a resolved path (caller frees).
static char *unix_marker_path(const char *name, bool abstract) {
  if (!abstract) {
    int error = 0;
    return resolve_path(name, &error);
  }
  char dir[512];
  if (temp_dir_path(dir, sizeof(dir)) == nullptr)
    return nullptr;
  char leaf[48];
  const char *prefix = ".wince-unix-abstract-";
  size_t pos = 0;
  for (const char *p = prefix; *p != '\0'; ++p)
    leaf[pos++] = *p;
  uint32_t h = unix_hash(name);
  for (int i = 7; i >= 0; --i) {
    int digit = static_cast<int>((h >> (4 * i)) & 0xf);
    leaf[pos++] = static_cast<char>(digit < 10 ? '0' + digit
                                               : 'a' + digit - 10);
  }
  leaf[pos] = '\0';
  size_t dir_len = str_len(dir);
  size_t leaf_len = str_len(leaf);
  auto *out = static_cast<char *>(heap_alloc(dir_len + 1 + leaf_len + 1));
  if (out == nullptr)
    return nullptr;
  inline_memcpy(out, dir, dir_len);
  out[dir_len] = '/';
  inline_memcpy(out + dir_len + 1, leaf, leaf_len + 1);
  return out;
}

// 0 on success, else an errno value (EEXIST when the name is
// already bound, which the caller reports as EADDRINUSE; a
// missing parent directory stays ENOENT, not EADDRINUSE).
static int unix_write_marker(const char *marker, int port, int type) {
  char text[64];
  size_t pos = 0;
  auto append = [&](const char *s) {
    while (*s != '\0' && pos + 1 < sizeof(text))
      text[pos++] = *s++;
  };
  auto append_uint = [&](uint32_t v) {
    char digits[12];
    int nd = 0;
    do {
      digits[nd++] = static_cast<char>('0' + v % 10);
      v /= 10;
    } while (v != 0);
    while (nd > 0 && pos + 1 < sizeof(text))
      text[pos++] = digits[--nd];
  };
  append(".wince-unix 1\n");
  append_uint(static_cast<uint32_t>(port));
  append(" ");
  append_uint(static_cast<uint32_t>(type));
  append("\n");
  text[pos] = '\0';
  auto fd = fd_open_flags(AT_FDCWD_VALUE, marker,
                          O_WRONLY_V | O_CREAT_V | O_EXCL_V);
  if (!fd.has_value())
    return fd.error();
  IoResult r = fd_write(fd.value(), text, pos);
  fd_close(fd.value());
  return r.error == 0 && r.value == pos ? 0 : EIO;
}

// Read a marker's loopback port/type.  0 or an errno value.
static int unix_read_marker(const char *marker, int *port, int *type) {
  auto fd = fd_open_flags(AT_FDCWD_VALUE, marker, O_RDONLY_V);
  if (!fd.has_value())
    return fd.error();
  char buf[128];
  IoResult r = fd_read(fd.value(), buf, sizeof(buf) - 1);
  fd_close(fd.value());
  if (r.error != 0)
    return r.error;
  buf[r.value] = '\0';
  const char *p = buf;
  const char *prefix = ".wince-unix 1\n";
  for (int i = 0; prefix[i] != '\0'; ++i)
    if (p[i] != prefix[i])
      return ECONNREFUSED; // a file, but not a socket marker
  p += 14;
  int values[2] = {0, 0};
  for (int v = 0; v < 2; ++v) {
    while (*p == ' ')
      ++p;
    if (*p < '0' || *p > '9')
      return ECONNREFUSED;
    while (*p >= '0' && *p <= '9')
      values[v] = values[v] * 10 + (*p++ - '0');
  }
  *port = values[0];
  *type = values[1];
  return 0;
}

static void unix_fill_addr(const char *name, bool abstract,
                           struct sockaddr *addr, socklen_t *len) {
  auto *un = reinterpret_cast<sockaddr_un_mini *>(addr);
  size_t name_len = name != nullptr ? str_len(name) : 0;
  socklen_t want = static_cast<socklen_t>(sizeof(sa_family_t) +
                                          (abstract ? 1 : 0) + name_len +
                                          (abstract ? 0 : 1));
  socklen_t cap = *len;
  if (cap >= sizeof(sa_family_t))
    un->sun_family = AF_UNIX;
  size_t room = cap > sizeof(sa_family_t) ? cap - sizeof(sa_family_t) : 0;
  size_t pos = 0;
  if (abstract && room > 0)
    un->sun_path[pos++] = '\0';
  size_t copy = name_len < room - pos ? name_len : room - pos;
  if (copy > 0)
    inline_memcpy(un->sun_path + pos, name, copy);
  pos += copy;
  if (!abstract && pos < room)
    un->sun_path[pos] = '\0';
  *len = want;
}

// Pending same-process pairings: connect() records the listener
// port it connected to; accept() claims it, which is how
// SCM_RIGHTS knows the peer is in this process.
struct UnixPending {
  int port = 0;
  WINCE_SOCKET sock = WINCE_INVALID_SOCKET;
};
static UnixPending unix_pending[64];

static void unix_pending_add(int port, WINCE_SOCKET sock) {
  sock_states_acquire();
  for (auto &entry : unix_pending)
    if (entry.sock == WINCE_INVALID_SOCKET) {
      entry.port = port;
      entry.sock = sock;
      break;
    }
  sock_states_release();
}

static WINCE_SOCKET unix_pending_claim(int port) {
  WINCE_SOCKET found = WINCE_INVALID_SOCKET;
  sock_states_acquire();
  for (auto &entry : unix_pending)
    if (entry.sock != WINCE_INVALID_SOCKET && entry.port == port) {
      found = entry.sock;
      entry.sock = WINCE_INVALID_SOCKET;
      entry.port = 0;
      break;
    }
  sock_states_release();
  return found;
}

static void unix_pair(WINCE_SOCKET a, WINCE_SOCKET b) {
  if (a == WINCE_INVALID_SOCKET || b == WINCE_INVALID_SOCKET)
    return;
  sock_states_acquire();
  struct sock_state *sa = sock_state_of(a, 1);
  struct sock_state *sb = sock_state_of(b, 1);
  if (sa != nullptr)
    sa->peer_sock = b;
  if (sb != nullptr)
    sb->peer_sock = a;
  sock_states_release();
}

static int unix_local_port(WINCE_SOCKET s) {
  struct sockaddr_in addr;
  int len = sizeof(addr);
  if (__wince_ws2_getsockname(s, &addr, &len) == WINCE_SOCKET_ERROR)
    return -1;
  return bswap16(addr.sin_port);
}

int sock_socket(int domain, int type, int protocol) {
  if (domain != AF_INET && domain != AF_INET6 && domain != AF_UNIX) {
    libc_errno = EAFNOSUPPORT;
    return -1;
  }
  int nonblock = (type & SOCK_NONBLOCK) != 0;
  int base_type = type & ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
  if (base_type < SOCK_STREAM || base_type > SOCK_SEQPACKET) {
    libc_errno = EPROTOTYPE;
    return -1;
  }
  if (domain == AF_UNIX && base_type != SOCK_STREAM &&
      base_type != SOCK_DGRAM) {
    libc_errno = EPROTOTYPE;
    return -1;
  }
  if (ensure_ws() != 0)
    return -1;
  int device_domain = domain == AF_UNIX ? AF_INET : domain;
  WINCE_SOCKET s = __wince_ws2_socket(device_domain, base_type, protocol);
  if (s == WINCE_INVALID_SOCKET)
    return fail_wsa();
  if (nonblock && set_nonblock_sock(s, 1) != 0) {
    int saved = libc_errno;
    __wince_ws2_closesocket(s);
    libc_errno = saved;
    return -1;
  }
  int fd = alloc_socket_fd(s, nonblock);
  if (fd < 0) {
    int saved = libc_errno;
    __wince_ws2_closesocket(s);
    libc_errno = saved;
    return -1;
  }
  sock_states_acquire();
  struct sock_state *st = sock_state_of(s, 1);
  if (st != nullptr) {
    st->family = domain;
    st->type = base_type;
    st->nonblock = nonblock;
  }
  sock_states_release();
  return fd;
}

int sock_bind(int fd, const struct sockaddr *addr, socklen_t len) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0 || check_addr(addr, len) != 0)
    return -1;
  if (addr->sa_family == AF_UNIX) {
    char name[108];
    bool abstract = false;
    if (unix_name(addr, len, name, sizeof(name), &abstract) < 0)
      return -1;
    char *marker = unix_marker_path(name, abstract);
    if (marker == nullptr) {
      libc_errno = ENOMEM;
      return -1;
    }
    // Bind the loopback side first so the marker carries a live
    // port; the marker create is exclusive, which is the
    // EADDRINUSE check.
    struct sockaddr_in loop{};
    loop.sin_family = AF_INET;
    loop.sin_port = 0;
    loop.sin_addr.s_addr = bswap32(0x7f000001u);
    if (__wince_ws2_bind(s, &loop, sizeof(loop)) == WINCE_SOCKET_ERROR) {
      heap_free(marker);
      return fail_wsa();
    }
    int port = unix_local_port(s);
    int type = SOCK_STREAM;
    sock_states_acquire();
    struct sock_state *st = sock_state_of(s, 1);
    if (st != nullptr && st->type != 0)
      type = st->type;
    sock_states_release();
    int marker_rc = port < 0 ? EIO : unix_write_marker(marker, port, type);
    if (marker_rc != 0) {
      heap_free(marker);
      libc_errno = marker_rc == EEXIST ? EADDRINUSE : marker_rc;
      return -1;
    }
    sock_states_acquire();
    st = sock_state_of(s, 1);
    if (st != nullptr) {
      heap_free(st->bound_path);
      heap_free(st->marker_path);
      st->bound_path = str_dup(name);
      st->marker_path = marker;
      st->abstract_name = abstract;
      st->family = AF_UNIX;
      marker = nullptr;
    }
    sock_states_release();
    heap_free(marker);
    return 0;
  }
  if (__wince_ws2_bind(s, addr, (int)len) == WINCE_SOCKET_ERROR)
    return fail_wsa();
  return 0;
}

int sock_listen(int fd, int backlog) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  if (backlog < 0)
    backlog = 0; /* SOMAXCONN-ish: device clamps */
  if (__wince_ws2_listen(s, backlog) == WINCE_SOCKET_ERROR)
    return fail_wsa();
  return 0;
}

int sock_accept4(int fd, struct sockaddr *addr, socklen_t *len, int flags) {
  if (flags & ~(SOCK_NONBLOCK | SOCK_CLOEXEC)) {
    libc_errno = EINVAL;
    return -1;
  }
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  /* SO_RCVTIMEO bounds sock_accept() too (local enforcement, see
   * wait_sock_ready); a nonblocking listener skips the wait. */
  if (wait_sock_ready(s, 0) != 0)
    return -1;
  int addrlen = len != nullptr ? (int)*len : 0;
  WINCE_SOCKET accepted =
      __wince_ws2_accept(s, addr, addr != nullptr ? &addrlen : nullptr);
  if (accepted == WINCE_INVALID_SOCKET)
    return fail_wsa();
  if (len != nullptr && addr != nullptr)
    *len = (socklen_t)addrlen;
  int nonblock = (flags & SOCK_NONBLOCK) != 0;
  if (set_nonblock_sock(accepted, nonblock) != 0) {
    int saved = libc_errno;
    __wince_ws2_closesocket(accepted);
    libc_errno = saved;
    return -1;
  }
  int newfd = alloc_socket_fd(accepted, nonblock);
  if (newfd < 0) {
    int saved = libc_errno;
    __wince_ws2_closesocket(accepted);
    libc_errno = saved;
    return -1;
  }
  // Carry AF_UNIX identity across accept and pair with a
  // same-process connector for SCM_RIGHTS.
  char *bound_copy = nullptr;
  int family = 0, type = 0;
  sock_states_acquire();
  struct sock_state *listener_state = sock_state_of(s, 0);
  if (listener_state != nullptr) {
    family = listener_state->family;
    type = listener_state->type;
    if (listener_state->bound_path != nullptr)
      bound_copy = str_dup(listener_state->bound_path);
  }
  struct sock_state *accepted_state = sock_state_of(accepted, 1);
  if (accepted_state != nullptr) {
    accepted_state->family = family;
    accepted_state->type = type;
    accepted_state->bound_path = bound_copy;
    bound_copy = nullptr;
    accepted_state->connected = true;
    accepted_state->nonblock = nonblock;
  }
  sock_states_release();
  heap_free(bound_copy);
  if (family == AF_UNIX) {
    int port = unix_local_port(s);
    if (port > 0) {
      WINCE_SOCKET peer = unix_pending_claim(port);
      if (peer != WINCE_INVALID_SOCKET)
        unix_pair(accepted, peer);
    }
    if (addr != nullptr && len != nullptr) {
      // Peer name is unknown for accepted unix sockets.
      unix_fill_addr("", false, addr, len);
    }
  }
  return newfd;
}

static int sock_accept(int fd, struct sockaddr *addr, socklen_t *len) {
  return sock_accept4(fd, addr, len, 0);
}

/* Winsock reports a nonblocking connect that cannot complete
 * immediately as WSAEWOULDBLOCK; POSIX reports EINPROGRESS, and
 * callers (Rust connect_timeout, poll-based connect loops) key
 * on exactly that.  Measured on device: connect_timeout to a
 * refused loopback port returned WouldBlock in ~3ms instead of
 * ConnectionRefused, because the EAGAIN was taken as the final
 * error and the poll/SO_ERROR completion path never ran. */
static int fail_connect_wsa(int fd) {
  int wsa = __wince_ws2_WSAGetLastError();
  if (wsa == 10035 /* WSAEWOULDBLOCK */ && fd_nonblock(fd)) {
    libc_errno = EINPROGRESS;
    return -1;
  }
  libc_errno = errno_from_wsa(wsa);
  return -1;
}

int sock_connect(int fd, const struct sockaddr *addr, socklen_t len) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0 || check_addr(addr, len) != 0)
    return -1;
  if (addr->sa_family == AF_UNIX) {
    char name[108];
    bool abstract = false;
    if (unix_name(addr, len, name, sizeof(name), &abstract) < 0)
      return -1;
    char *marker = unix_marker_path(name, abstract);
    if (marker == nullptr) {
      libc_errno = ENOMEM;
      return -1;
    }
    int port = 0, marker_type = 0;
    int rc = unix_read_marker(marker, &port, &marker_type);
    heap_free(marker);
    if (rc != 0) {
      // A missing pathname socket is ENOENT; a missing abstract
      // name is ECONNREFUSED (there is no file to be absent).
      libc_errno = abstract && rc == ENOENT ? ECONNREFUSED : rc;
      return -1;
    }
    {
      int own_type = 0;
      sock_states_acquire();
      struct sock_state *st = sock_state_of(s, 0);
      if (st != nullptr)
        own_type = st->type;
      sock_states_release();
      if (own_type != 0 && marker_type != 0 && own_type != marker_type) {
        libc_errno = EPROTOTYPE;
        return -1;
      }
    }
    struct sockaddr_in loop{};
    loop.sin_family = AF_INET;
    loop.sin_port = bswap16(static_cast<uint16_t>(port));
    loop.sin_addr.s_addr = bswap32(0x7f000001u);
    if (__wince_ws2_connect(s, &loop, sizeof(loop)) == WINCE_SOCKET_ERROR)
      return fail_connect_wsa(fd);
    unix_pending_add(port, s);
    sock_states_acquire();
    struct sock_state *st = sock_state_of(s, 1);
    if (st != nullptr) {
      heap_free(st->peer_path);
      st->peer_path = str_dup(name);
      st->abstract_name = abstract;
      st->family = AF_UNIX;
      st->connected = true;
    }
    sock_states_release();
    return 0;
  }
  if (__wince_ws2_connect(s, addr, (int)len) == WINCE_SOCKET_ERROR)
    return fail_connect_wsa(fd);
  sock_states_acquire();
  struct sock_state *st = sock_state_of(s, 1);
  if (st != nullptr)
    st->connected = true;
  sock_states_release();
  return 0;
}

int sock_shutdown(int fd, int how) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  if (how < SHUT_RD || how > SHUT_RDWR) {
    libc_errno = EINVAL;
    return -1;
  }
  if (__wince_ws2_shutdown(s, how) == WINCE_SOCKET_ERROR)
    return fail_wsa();
  fd_mark_shutdown(fd, how);
  return 0;
}

int sock_getsockname(int fd, struct sockaddr *addr, socklen_t *len) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  if (addr == nullptr || len == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  {
    char *bound_copy = nullptr;
    bool abstract = false;
    bool is_unix = false;
    sock_states_acquire();
    struct sock_state *st = sock_state_of(s, 0);
    if (st != nullptr && st->family == AF_UNIX) {
      is_unix = true;
      abstract = st->abstract_name;
      if (st->bound_path != nullptr)
        bound_copy = str_dup(st->bound_path);
    }
    sock_states_release();
    if (is_unix) {
      unix_fill_addr(bound_copy != nullptr ? bound_copy : "", abstract,
                     addr, len);
      heap_free(bound_copy);
      return 0;
    }
  }
  int addrlen = (int)*len;
  if (__wince_ws2_getsockname(s, addr, &addrlen) == WINCE_SOCKET_ERROR)
    return fail_wsa();
  *len = (socklen_t)addrlen;
  return 0;
}

int sock_getpeername(int fd, struct sockaddr *addr, socklen_t *len) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  if (addr == nullptr || len == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  {
    char *peer_copy = nullptr;
    bool abstract = false;
    bool is_unix = false;
    bool connected = false;
    sock_states_acquire();
    struct sock_state *st = sock_state_of(s, 0);
    if (st != nullptr && st->family == AF_UNIX) {
      is_unix = true;
      abstract = st->abstract_name;
      connected = st->connected;
      if (st->peer_path != nullptr)
        peer_copy = str_dup(st->peer_path);
    }
    sock_states_release();
    if (is_unix) {
      if (!connected) {
        heap_free(peer_copy);
        libc_errno = ENOTCONN;
        return -1;
      }
      unix_fill_addr(peer_copy != nullptr ? peer_copy : "", abstract, addr,
                     len);
      heap_free(peer_copy);
      return 0;
    }
  }
  int addrlen = (int)*len;
  if (__wince_ws2_getpeername(s, addr, &addrlen) == WINCE_SOCKET_ERROR)
    return fail_wsa();
  *len = (socklen_t)addrlen;
  return 0;
}

/* --- socket options (with the translations POSIX requires) -------- */

int sock_setsockopt(int fd, int level, int optname, const void *optval,
               socklen_t optlen) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  if (optval == nullptr && optlen != 0) {
    libc_errno = EFAULT;
    return -1;
  }
  if (level == SOL_SOCKET &&
      (optname == SO_RCVTIMEO || optname == SO_SNDTIMEO)) {
    if (optlen < sizeof(struct timeval)) {
      libc_errno = EINVAL;
      return -1;
    }
    const struct timeval *tv = (const struct timeval *)optval;
    if (tv->tv_sec < 0 || tv->tv_usec < 0) {
      libc_errno = EINVAL;
      return -1;
    }
    /* Not passed to the device: CE ws2 returns WSAENOPROTOOPT for
     * both timeout options (measured).  Store locally instead;
     * wait_sock_ready enforces it.  0 means wait forever.  A
     * sub-millisecond nonzero timeout rounds up to 1ms rather
     * than becoming infinite. */
    uint64_t ms = (uint64_t)tv->tv_sec * 1000 +
                  (uint64_t)((tv->tv_usec + 999) / 1000);
    if (ms > 0xFFFFFFFEu)
      ms = 0xFFFFFFFEu;
    sock_states_acquire();
    struct sock_state *st = sock_state_of(s, 1);
    if (st != nullptr) {
      if (optname == SO_RCVTIMEO)
        st->rcv_ms = (uint32_t)ms;
      else
        st->snd_ms = (uint32_t)ms;
    }
    sock_states_release();
    return 0;
  }
  if (level == SOL_SOCKET && optname == 16 /* SO_PASSCRED */) {
    if (optlen < sizeof(int)) {
      libc_errno = EINVAL;
      return -1;
    }
    sock_states_acquire();
    struct sock_state *st = sock_state_of(s, 1);
    if (st != nullptr)
      st->passcred = *static_cast<const int *>(optval) != 0;
    sock_states_release();
    return 0;
  }
  if (level == SOL_SOCKET && optname == SO_LINGER) {
    if (optlen < sizeof(struct linger)) {
      libc_errno = EINVAL;
      return -1;
    }
    const struct linger *ling = (const struct linger *)optval;
    struct {
      uint16_t onoff;
      uint16_t linger;
    } dev = {(uint16_t)(ling->l_onoff != 0),
             (uint16_t)(ling->l_linger < 0 ? 0 : ling->l_linger)};
    if (__wince_ws2_setsockopt(s, level, optname, (const char *)&dev,
                               (int)sizeof(dev)) == WINCE_SOCKET_ERROR)
      return fail_wsa();
    return 0;
  }
  if (__wince_ws2_setsockopt(s, level, optname, (const char *)optval,
                             (int)optlen) == WINCE_SOCKET_ERROR)
    return fail_wsa();
  return 0;
}

int sock_getsockopt(int fd, int level, int optname, void *optval,
               socklen_t *optlen) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  if (optval == nullptr || optlen == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  if (level == SOL_SOCKET &&
      (optname == SO_RCVTIMEO || optname == SO_SNDTIMEO)) {
    if (*optlen < sizeof(struct timeval)) {
      libc_errno = EINVAL;
      return -1;
    }
    /* Stored locally (CE ws2 does not implement the option);
     * never set means 0 = wait forever. */
    sock_states_acquire();
    struct sock_state *st = sock_state_of(s, 0);
    uint32_t ms = st == nullptr ? 0
                             : (optname == SO_RCVTIMEO ? st->rcv_ms
                                                       : st->snd_ms);
    sock_states_release();
    struct timeval *tv = (struct timeval *)optval;
    tv->tv_sec = (time_t)(ms / 1000);
    tv->tv_usec = (long)(ms % 1000) * 1000;
    *optlen = sizeof(struct timeval);
    return 0;
  }
  if (level == SOL_SOCKET && optname == 16 /* SO_PASSCRED */) {
    if (*optlen < sizeof(int)) {
      libc_errno = EINVAL;
      return -1;
    }
    sock_states_acquire();
    struct sock_state *st = sock_state_of(s, 0);
    *static_cast<int *>(optval) =
        st != nullptr && st->passcred ? 1 : 0;
    sock_states_release();
    *optlen = sizeof(int);
    return 0;
  }
  if (level == SOL_SOCKET && optname == SO_LINGER) {
    if (*optlen < sizeof(struct linger)) {
      libc_errno = EINVAL;
      return -1;
    }
    struct {
      uint16_t onoff;
      uint16_t linger;
    } dev = {0, 0};
    int len = (int)sizeof(dev);
    if (__wince_ws2_getsockopt(s, level, optname, (char *)&dev, &len) ==
        WINCE_SOCKET_ERROR)
      return fail_wsa();
    struct linger *ling = (struct linger *)optval;
    ling->l_onoff = dev.onoff;
    ling->l_linger = dev.linger;
    *optlen = sizeof(struct linger);
    return 0;
  }
  int len = (int)*optlen;
  if (__wince_ws2_getsockopt(s, level, optname, (char *)optval, &len) ==
      WINCE_SOCKET_ERROR)
    return fail_wsa();
  if (level == SOL_SOCKET && optname == SO_ERROR && len >= (int)sizeof(int)) {
    /* Device reports a WSA code; POSIX callers expect an libc_errno. */
    int *err = (int *)optval;
    *err = errno_from_wsa(*err);
  }
  *optlen = (socklen_t)len;
  return 0;
}

/* --- data transfer -------------------------------------------------- */

/* MSG_DONTWAIT has no device flag: toggle FIONBIO around the call
 * when the socket is currently blocking.  This is not atomic
 * against other threads using the same sock_socket (documented). */
static int begin_dontwait(int fd, WINCE_SOCKET s, int flags, int *toggled) {
  *toggled = 0;
  if ((flags & MSG_DONTWAIT) == 0)
    return 0;
  if (fd_nonblock(fd))
    return 0; /* already nonblocking (or bad fd, handled earlier) */
  if (set_nonblock_sock(s, 1) != 0)
    return -1;
  *toggled = 1;
  return 0;
}

static void end_dontwait(WINCE_SOCKET s, int toggled) {
  if (toggled) {
    int saved = libc_errno;
    set_nonblock_sock(s, 0);
    libc_errno = saved;
  }
}

static int device_flags(int flags) {
  return flags & (MSG_OOB | MSG_PEEK | MSG_DONTROUTE);
}

static int clamp_len(size_t len) {
  return len > 0x40000000u ? 0x40000000 : (int)len;
}

static ssize_t send_common(int fd, const void *buf, size_t len, int flags,
                           const struct sockaddr *addr, socklen_t addrlen,
                           int use_addr) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  if (fd_shutdown_wr(fd)) {
    libc_errno = EPIPE;
    return -1;
  }
  if (buf == nullptr && len != 0) {
    libc_errno = EFAULT;
    return -1;
  }
  struct sockaddr_in unix_loop{};
  if (use_addr && addr != nullptr && addr->sa_family == AF_UNIX) {
    char name[108];
    bool abstract = false;
    if (unix_name(addr, addrlen, name, sizeof(name), &abstract) < 0)
      return -1;
    char *marker = unix_marker_path(name, abstract);
    if (marker == nullptr) {
      libc_errno = ENOMEM;
      return -1;
    }
    int port = 0, marker_type = 0;
    int rc = unix_read_marker(marker, &port, &marker_type);
    heap_free(marker);
    if (rc != 0) {
      libc_errno = rc;
      return -1;
    }
    unix_loop.sin_family = AF_INET;
    unix_loop.sin_port = bswap16(static_cast<uint16_t>(port));
    unix_loop.sin_addr.s_addr = bswap32(0x7f000001u);
    addr = reinterpret_cast<const struct sockaddr *>(&unix_loop);
    addrlen = sizeof(unix_loop);
  } else if (use_addr && addr != nullptr &&
             check_addr(addr, addrlen) != 0) {
    return -1;
  }
  /* SO_SNDTIMEO, enforced locally (CE ws2 has no such option). */
  if ((flags & MSG_DONTWAIT) == 0 && wait_sock_ready(s, 1) != 0)
    return -1;
  int toggled;
  if (begin_dontwait(fd, s, flags, &toggled) != 0)
    return -1;
  int rc;
  if (use_addr)
    rc = __wince_ws2_sendto(s, (const char *)buf, clamp_len(len),
                            device_flags(flags), addr,
                            addr != nullptr ? (int)addrlen : 0);
  else
    rc = __wince_ws2_send(s, (const char *)buf, clamp_len(len),
                          device_flags(flags));
  int wsa = rc == WINCE_SOCKET_ERROR ? __wince_ws2_WSAGetLastError() : 0;
  end_dontwait(s, toggled);
  if (rc == WINCE_SOCKET_ERROR) {
    /* POSIX send/write to a dead peer is EPIPE, not ECONNRESET. */
    libc_errno = (wsa == 10053 || wsa == 10054) ? EPIPE : errno_from_wsa(wsa);
    return -1;
  }
  return rc;
}

static ssize_t recv_common(int fd, void *buf, size_t len, int flags,
                           struct sockaddr *addr, socklen_t *addrlen,
                           int use_addr) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  if (fd_shutdown_rd(fd))
    return 0; // EOF after shutdown(SHUT_RD)
  if (buf == nullptr && len != 0) {
    libc_errno = EFAULT;
    return -1;
  }
  /* SO_RCVTIMEO, enforced locally (CE ws2 has no such option).
   * The wait bounds the first device recv; a MSG_WAITALL loop
   * after partial data can still block in the device. */
  if ((flags & MSG_DONTWAIT) == 0 && wait_sock_ready(s, 0) != 0)
    return -1;
  int toggled;
  if (begin_dontwait(fd, s, flags, &toggled) != 0)
    return -1;
  int waitall = (flags & MSG_WAITALL) != 0 && (flags & MSG_PEEK) == 0;
  size_t done = 0;
  ssize_t result;
  for (;;) {
    int addrlen_int = (use_addr && addr != nullptr && addrlen != nullptr)
                          ? (int)*addrlen
                          : 0;
    int rc;
    if (use_addr)
      rc = __wince_ws2_recvfrom(s, (char *)buf + done,
                                clamp_len(len - done), device_flags(flags),
                                addr,
                                addr != nullptr ? &addrlen_int : nullptr);
    else
      rc = __wince_ws2_recv(s, (char *)buf + done, clamp_len(len - done),
                            device_flags(flags));
    if (rc == WINCE_SOCKET_ERROR) {
      int wsa = __wince_ws2_WSAGetLastError();
      if (done > 0) {
        result = (ssize_t)done;
      } else {
        libc_errno = errno_from_wsa(wsa);
        result = -1;
      }
      break;
    }
    if (use_addr && addr != nullptr && addrlen != nullptr) {
      // AF_UNIX sockets report the peer path (when known), not
      // the loopback address the device saw.
      char *peer_copy = nullptr;
      bool is_unix = false;
      sock_states_acquire();
      struct sock_state *st = sock_state_of(s, 0);
      if (st != nullptr && st->family == AF_UNIX) {
        is_unix = true;
        if (st->peer_path != nullptr)
          peer_copy = str_dup(st->peer_path);
      }
      sock_states_release();
      if (is_unix) {
        socklen_t cap = *addrlen;
        unix_fill_addr(peer_copy != nullptr ? peer_copy : "", false, addr,
                       &cap);
        *addrlen = cap;
        heap_free(peer_copy);
      } else {
        *addrlen = (socklen_t)addrlen_int;
      }
    }
    done += (size_t)rc;
    if (!waitall || rc == 0 || done >= len) {
      result = (ssize_t)done;
      break;
    }
  }
  end_dontwait(s, toggled);
  return result;
}

ssize_t sock_send(int fd, const void *buf, size_t len, int flags) {
  return send_common(fd, buf, len, flags, nullptr, 0, 0);
}

ssize_t sock_sendto(int fd, const void *buf, size_t len, int flags,
               const struct sockaddr *addr, socklen_t addrlen) {
  return send_common(fd, buf, len, flags, addr, addrlen, 1);
}

ssize_t sock_recv(int fd, void *buf, size_t len, int flags) {
  return recv_common(fd, buf, len, flags, nullptr, nullptr, 0);
}

ssize_t sock_recvfrom(int fd, void *buf, size_t len, int flags,
                 struct sockaddr *addr, socklen_t *addrlen) {
  return recv_common(fd, buf, len, flags, addr, addrlen, 1);
}

/* Weak-hook targets for read/write/close in fd.cpp.  Read/write
 * return the byte count or -1 with *error set to an errno value;
 * close returns 0 or an errno value. */
int64_t socket_hook_read(WINCE_SOCKET sock, void *buf, size_t count,
                         int *error) {
  if (wait_sock_ready(sock, 0) != 0) {
    *error = libc_errno;
    return -1;
  }
  int rc = __wince_ws2_recv(sock, (char *)buf, clamp_len(count), 0);
  if (rc == WINCE_SOCKET_ERROR) {
    fail_wsa();
    *error = libc_errno;
    return -1;
  }
  return rc;
}

int64_t socket_hook_write(WINCE_SOCKET sock, const void *buf, size_t count,
                          int *error) {
  if (wait_sock_ready(sock, 1) != 0) {
    *error = libc_errno;
    return -1;
  }
  int rc = __wince_ws2_send(sock, (const char *)buf, clamp_len(count), 0);
  if (rc == WINCE_SOCKET_ERROR) {
    int wsa = __wince_ws2_WSAGetLastError();
    *error = (wsa == 10053 || wsa == 10054) ? EPIPE : errno_from_wsa(wsa);
    return -1;
  }
  return rc;
}

int socket_hook_close(WINCE_SOCKET sock) {
  int rc = __wince_ws2_closesocket(sock);
  sock_state_forget(sock); /* SOCKET value may be recycled */
  if (rc == WINCE_SOCKET_ERROR) {
    fail_wsa();
    return libc_errno;
  }
  return 0;
}

/* sendmsg/recvmsg via a gather/scatter copy, with ancillary
 * data: SCM_RIGHTS between same-process peers (fd queue on the
 * peer's sock_state), across processes through the broker in
 * complete.cpp (connected AF_UNIX only; a datagram socket with
 * no connected peer has no channel identity to broker over and
 * still fails ENOTSUP), and SCM_CREDENTIALS/SO_PASSCRED.
 * Ordering note: the fd batch is queued/written at send time,
 * before the data; a plain recv() that consumes the data first
 * leaves the batch for the next recvmsg(). */
static ssize_t iov_total(const struct iovec *iov, size_t iovcnt) {
  if (iovcnt < 0 || iovcnt > 1024 || (iovcnt > 0 && iov == nullptr)) {
    libc_errno = EINVAL;
    return -1;
  }
  size_t total = 0;
  for (size_t i = 0; i < iovcnt; ++i) {
    if (iov[i].iov_base == nullptr && iov[i].iov_len != 0) {
      libc_errno = EFAULT;
      return -1;
    }
    total += iov[i].iov_len;
    if (total > 0x40000000u) {
      libc_errno = EMSGSIZE;
      return -1;
    }
  }
  return (ssize_t)total;
}

namespace {
[[maybe_unused]] constexpr size_t CMSG_ALIGN_V(size_t len) {
  return (len + sizeof(size_t) - 1) & ~(sizeof(size_t) - 1);
}
[[maybe_unused]] constexpr int SCM_RIGHTS_V = 1;
[[maybe_unused]] constexpr int SCM_CREDENTIALS_V = 2;
} // namespace

ssize_t sock_sendmsg(int fd, const struct msghdr *msg, int flags) {
  if (msg == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  // An inherited AF_UNIX end is a pipe-file fd (spawn proxy),
  // not a socket: data goes through the proxy files and
  // ancillary data brokers over the proxy base key.
  bool pipe_unix = fd_pipe_unix(fd);
  WINCE_SOCKET s = WINCE_INVALID_SOCKET;
  if (!pipe_unix && sock_of(fd, &s) != 0)
    return -1;
  // Parse ancillary data first; nothing is sent on a bad cmsg.
  int send_fds[16];
  int send_count = 0;
  bool send_cred = false;
  // Validate the iovec before queueing anything: a malformed
  // message must not leave an fd batch queued for a later recv.
  ssize_t iov_check = iov_total(msg->msg_iov, msg->msg_iovlen);
  if (iov_check < 0)
    return -1;
  if (msg->msg_control != nullptr && msg->msg_controllen != 0) {
    if (msg->msg_controllen < sizeof(struct cmsghdr)) {
      libc_errno = EINVAL; // truncated control buffer
      return -1;
    }
    size_t offset = 0;
    while (offset + sizeof(struct cmsghdr) <= msg->msg_controllen) {
      const auto *cmsg = reinterpret_cast<const struct cmsghdr *>(
          static_cast<const char *>(msg->msg_control) + offset);
      if (cmsg->cmsg_len < CMSG_ALIGN_V(sizeof(struct cmsghdr)) ||
          offset + cmsg->cmsg_len > msg->msg_controllen) {
        libc_errno = EINVAL; // malformed length
        return -1;
      }
      if (cmsg->cmsg_level != SOL_SOCKET && cmsg->cmsg_level != 1) {
        // Well-formed, but no protocol here takes ancillary
        // data at that level (IP_TOS-style cmsgs included).
        libc_errno = ENOTSUP;
        return -1;
      }
      const char *data =
          reinterpret_cast<const char *>(cmsg) + CMSG_ALIGN_V(sizeof(*cmsg));
      size_t data_len = cmsg->cmsg_len - CMSG_ALIGN_V(sizeof(*cmsg));
      if (cmsg->cmsg_type == SCM_RIGHTS_V) {
        if (data_len == 0 || data_len % sizeof(int) != 0) {
          libc_errno = EINVAL;
          return -1;
        }
        size_t count = data_len / sizeof(int);
        if (send_count + static_cast<int>(count) > 16) {
          libc_errno = EMSGSIZE;
          return -1;
        }
        for (size_t i = 0; i < count; ++i) {
          int one;
          inline_memcpy(&one, data + i * sizeof(int), sizeof(int));
          if (!fd_is_open(one)) {
            libc_errno = EBADF;
            return -1;
          }
          send_fds[send_count++] = one;
        }
      } else if (cmsg->cmsg_type == SCM_CREDENTIALS_V) {
        struct {
          int pid;
          unsigned int uid;
          unsigned int gid;
        } cred;
        if (data_len != sizeof(cred)) {
          libc_errno = EINVAL;
          return -1;
        }
        inline_memcpy(&cred, data, sizeof(cred));
        // Only this process's own synthetic pid (or 0, meaning
        // "fill it in") and its virtual effective uid/gid are
        // truthful.  Anything else would deliver credentials
        // that do not describe the sender.
        if ((cred.pid != 0 && cred.pid != proc_self_pid()) ||
            cred.uid !=
                static_cast<unsigned int>(complete::identity_euid()) ||
            cred.gid !=
                static_cast<unsigned int>(complete::identity_egid())) {
          libc_errno = EPERM;
          return -1;
        }
        send_cred = true;
      } else {
        libc_errno = ENOTSUP; // unsupported SOL_SOCKET cmsg type
        return -1;
      }
      offset += CMSG_ALIGN_V(cmsg->cmsg_len);
    }
    if (offset != 0 && offset < msg->msg_controllen &&
        msg->msg_controllen - offset >= sizeof(struct cmsghdr)) {
      libc_errno = EINVAL;
      return -1;
    }
  }
  ScmBatch *batch = nullptr;
  char *broker_token = nullptr;
  WINCE_SOCKET peer = WINCE_INVALID_SOCKET;
  if (send_count > 0 || send_cred) {
    int family = 0;
    bool connected = false;
    char *proxy_base = nullptr;
    if (pipe_unix) {
      family = AF_UNIX;
      connected = true;
      const char *base = fd_path(fd);
      proxy_base = base != nullptr ? str_dup(base) : nullptr;
    } else {
      sock_states_acquire();
      struct sock_state *st = sock_state_of(s, 0);
      if (st != nullptr) {
        peer = st->peer_sock;
        family = st->family;
        connected = st->connected;
        if (st->proxy_base != nullptr)
          proxy_base = str_dup(st->proxy_base);
      }
      sock_states_release();
    }
    if (proxy_base != nullptr) {
      // One end of this connection lives in a spawned child
      // as a pipe-file fd: the same-process queue would strand
      // the batch in this process.  Broker over the proxy
      // base key, which the child end claims from.
      int rc = complete::broker_prepare_key(proxy_base, send_fds,
                                            send_count, send_cred,
                                            &broker_token);
      heap_free(proxy_base);
      if (rc != 0) {
        libc_errno = rc;
        return -1;
      }
    } else if (peer == WINCE_INVALID_SOCKET) {
      // Cross-process peer: broker the batch (complete.cpp).
      // Only connected AF_UNIX has a channel identity; anything
      // else (TCP, unconnected datagram) is ENOTSUP, as on
      // Linux for non-unix sockets.
      if (family != AF_UNIX || !connected) {
        libc_errno = ENOTSUP;
        return -1;
      }
      int rc = complete::broker_prepare(fd, send_fds, send_count,
                                        send_cred, &broker_token);
      if (rc != 0) {
        libc_errno = rc;
        return -1;
      }
    } else {
    batch = static_cast<ScmBatch *>(heap_alloc(sizeof(ScmBatch)));
    if (batch == nullptr) {
      libc_errno = ENOMEM;
      return -1;
    }
    *batch = ScmBatch{};
    batch->has_cred = send_cred;
    batch->cred_pid = proc_self_pid();
    batch->cred_uid = static_cast<uint32_t>(complete::identity_euid());
    batch->cred_gid = static_cast<uint32_t>(complete::identity_egid());
    for (int i = 0; i < send_count; ++i) {
      auto duped = fd_dup(send_fds[i], 0, -1);
      if (!duped.has_value()) {
        for (int j = 0; j < batch->count; ++j)
          fd_close(batch->fds[j]);
        heap_free(batch);
        libc_errno = duped.error();
        return -1;
      }
      batch->fds[batch->count++] = duped.value();
    }
    sock_states_acquire();
    struct sock_state *peer_state = sock_state_of(peer, 1);
    if (peer_state == nullptr) {
      sock_states_release();
      for (int j = 0; j < batch->count; ++j)
        fd_close(batch->fds[j]);
      heap_free(batch);
      libc_errno = ENOTSUP;
      return -1;
    }
    if (peer_state->scm_tail != nullptr)
      peer_state->scm_tail->next = batch;
    else
      peer_state->scm_head = batch;
    peer_state->scm_tail = batch;
    sock_states_release();
    }
  }
  ssize_t total = iov_total(msg->msg_iov, msg->msg_iovlen);
  if (total < 0)
    return -1;
  char *buf = (char *)heap_alloc(total > 0 ? (size_t)total : 1);
  if (buf == nullptr) {
    libc_errno = ENOMEM;
    return -1;
  }
  size_t off = 0;
  for (size_t i = 0; i < msg->msg_iovlen; ++i) {
    inline_memcpy(buf + off, msg->msg_iov[i].iov_base, msg->msg_iov[i].iov_len);
    off += msg->msg_iov[i].iov_len;
  }
  ssize_t rc;
  if (pipe_unix) {
    size_t done = 0;
    rc = 0;
    while (done < (size_t)total) {
      IoResult wrote = fd_write(fd, buf + done, (size_t)total - done);
      if (wrote.error != 0 || wrote.value == 0) {
        rc = -1;
        libc_errno = wrote.error != 0 ? wrote.error : EIO;
        break;
      }
      done += wrote.value;
    }
    if (rc == 0)
      rc = total;
  } else {
    rc = sock_sendto(fd, buf, (size_t)total, flags,
                     (const struct sockaddr *)msg->msg_name,
                     msg->msg_namelen);
  }
  heap_free(buf);
  if (rc < 0 && broker_token != nullptr) {
    // The message did not go out; withdraw the transfer file so
    // the batch is not delivered on its own.
    complete::broker_rollback(broker_token);
    broker_token = nullptr;
  }
  heap_free(broker_token);
  if (rc < 0 && batch != nullptr) {
    // The message did not go out; take the fd batch back off
    // the peer's queue so it is not delivered on its own.
    sock_states_acquire();
    struct sock_state *peer_state = sock_state_of(peer, 0);
    if (peer_state != nullptr) {
      ScmBatch **link = &peer_state->scm_head;
      while (*link != nullptr && *link != batch)
        link = &(*link)->next;
      if (*link == batch) {
        *link = batch->next;
        if (peer_state->scm_tail == batch)
          peer_state->scm_tail = nullptr;
        batch->next = nullptr;
      } else {
        batch = nullptr; // already received; nothing to roll back
      }
    }
    sock_states_release();
    if (batch != nullptr) {
      for (int i = 0; i < batch->count; ++i)
        fd_close(batch->fds[i]);
      heap_free(batch);
    }
  }
  return rc;
}

ssize_t sock_recvmsg(int fd, struct msghdr *msg, int flags) {
  if (msg == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  // Inherited AF_UNIX end (pipe-file fd): see sock_sendmsg.
  bool pipe_unix = fd_pipe_unix(fd);
  WINCE_SOCKET s = WINCE_INVALID_SOCKET;
  if (!pipe_unix && sock_of(fd, &s) != 0)
    return -1;
  ssize_t total = iov_total(msg->msg_iov, msg->msg_iovlen);
  if (total < 0)
    return -1;
  char *buf = (char *)heap_alloc(total > 0 ? (size_t)total : 1);
  if (buf == nullptr) {
    libc_errno = ENOMEM;
    return -1;
  }
  socklen_t addrlen = msg->msg_namelen;
  ssize_t rc;
  if (pipe_unix) {
    if (total == 0) {
      rc = 0;
    } else if ((flags & MSG_DONTWAIT) != 0 &&
               !fd_pipe_ready(fd, false)) {
      heap_free(buf);
      libc_errno = EAGAIN;
      return -1;
    } else {
      IoResult got = fd_read(fd, buf, (size_t)total);
      if (got.error != 0) {
        heap_free(buf);
        libc_errno = got.error;
        return -1;
      }
      rc = static_cast<ssize_t>(got.value);
    }
  } else {
    rc = sock_recvfrom(fd, buf, (size_t)total, flags,
                       (struct sockaddr *)msg->msg_name,
                       msg->msg_name != nullptr ? &addrlen : nullptr);
  }
  if (rc >= 0) {
    msg->msg_namelen = addrlen;
    msg->msg_flags = 0;
    size_t off = 0;
    size_t remaining = (size_t)rc;
    for (size_t i = 0; i < msg->msg_iovlen && remaining > 0; ++i) {
      size_t chunk = msg->msg_iov[i].iov_len < remaining
                         ? msg->msg_iov[i].iov_len
                         : remaining;
      inline_memcpy(msg->msg_iov[i].iov_base, buf + off, chunk);
      off += chunk;
      remaining -= chunk;
    }
    // Ancillary data: pop one queued batch when the caller gave
    // a control buffer; SO_PASSCRED synthesises credentials even
    // without an explicit SCM_CREDENTIALS batch.
    if (msg->msg_control != nullptr && msg->msg_controllen != 0) {
      ScmBatch *batch = nullptr;
      bool passcred = false;
      char *proxy_base = nullptr;
      if (pipe_unix) {
        const char *base = fd_path(fd);
        proxy_base = base != nullptr ? str_dup(base) : nullptr;
      } else {
        sock_states_acquire();
        struct sock_state *st = sock_state_of(s, 0);
        if (st != nullptr) {
          passcred = st->passcred;
          if (st->proxy_base != nullptr)
            proxy_base = str_dup(st->proxy_base);
          batch = st->scm_head;
          if (batch != nullptr) {
            st->scm_head = batch->next;
            if (st->scm_head == nullptr)
              st->scm_tail = nullptr;
            batch->next = nullptr;
          }
        }
        sock_states_release();
      }
      // Cross-process batch: claim the oldest broker transfer
      // when no same-process batch queued.  A proxied
      // connection brokers over the proxy-base key; a plain
      // connected AF_UNIX socket over its port pair.
      complete::BrokerBatch broker_batch;
      bool have_broker = false;
      if (batch == nullptr) {
        int claimed = proxy_base != nullptr
                          ? complete::broker_claim_key(proxy_base,
                                                       &broker_batch)
                          : complete::broker_claim(fd, &broker_batch);
        if (claimed > 0) {
          have_broker = true;
        } else if (claimed < 0) {
          msg->msg_flags |= MSG_CTRUNC; // batch lost in transit
        }
      }
      size_t used = 0;
      auto emit = [&](int type, const void *data, size_t data_len) {
        size_t need = CMSG_ALIGN_V(sizeof(struct cmsghdr)) + data_len;
        if (used + need > msg->msg_controllen) {
          msg->msg_flags |= MSG_CTRUNC;
          return false;
        }
        auto *cmsg = reinterpret_cast<struct cmsghdr *>(
            static_cast<char *>(msg->msg_control) + used);
        cmsg->cmsg_len = CMSG_ALIGN_V(sizeof(*cmsg)) + data_len;
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = type;
        inline_memcpy(static_cast<char *>(msg->msg_control) + used +
                          CMSG_ALIGN_V(sizeof(*cmsg)),
                      data, data_len);
        used += CMSG_ALIGN_V(cmsg->cmsg_len);
        return true;
      };
      if (batch != nullptr && batch->count > 0) {
        if (!emit(SCM_RIGHTS_V, batch->fds,
                  static_cast<size_t>(batch->count) * sizeof(int))) {
          for (int i = 0; i < batch->count; ++i)
            fd_close(batch->fds[i]);
        }
      } else if (have_broker && broker_batch.count > 0) {
        if (!emit(SCM_RIGHTS_V, broker_batch.fds,
                  static_cast<size_t>(broker_batch.count) * sizeof(int))) {
          for (int i = 0; i < broker_batch.count; ++i)
            fd_close(broker_batch.fds[i]);
        }
      }
      if ((batch != nullptr && batch->has_cred) ||
          (have_broker && broker_batch.has_cred) || passcred) {
        struct {
          int pid;
          unsigned int uid;
          unsigned int gid;
        } cred;
        if (batch != nullptr && batch->has_cred) {
          cred = {batch->cred_pid, batch->cred_uid, batch->cred_gid};
        } else if (have_broker && broker_batch.has_cred) {
          cred = {broker_batch.cred_pid, broker_batch.cred_uid,
                  broker_batch.cred_gid};
        } else {
          // SO_PASSCRED with no explicit batch: the peer is
          // another process (or this one); only our own identity
          // is known truthfully here, which is the same-process
          // case this synthesis has always covered.  Cross-
          // process senders that want credentials send
          // SCM_CREDENTIALS, which the broker carries.
          cred = {proc_self_pid(),
                  static_cast<unsigned int>(complete::identity_euid()),
                  static_cast<unsigned int>(complete::identity_egid())};
        }
        emit(SCM_CREDENTIALS_V, &cred, sizeof(cred));
      }
      msg->msg_controllen = used;
      heap_free(batch);
      heap_free(proxy_base);
    } else {
      msg->msg_controllen = 0;
      // No control buffer: ancillary data is discarded and
      // MSG_CTRUNC says so, instead of the batch (and its fds)
      // staying queued for an unrelated later recvmsg.
      ScmBatch *batch = nullptr;
      char *proxy_base = nullptr;
      if (pipe_unix) {
        const char *base = fd_path(fd);
        proxy_base = base != nullptr ? str_dup(base) : nullptr;
      } else {
        sock_states_acquire();
        struct sock_state *st = sock_state_of(s, 0);
        if (st != nullptr) {
          if (st->proxy_base != nullptr)
            proxy_base = str_dup(st->proxy_base);
          if (st->scm_head != nullptr) {
            batch = st->scm_head;
            st->scm_head = batch->next;
            if (st->scm_head == nullptr)
              st->scm_tail = nullptr;
            batch->next = nullptr;
          }
        }
        sock_states_release();
      }
      if (batch != nullptr) {
        msg->msg_flags |= MSG_CTRUNC;
        for (int i = 0; i < batch->count; ++i)
          fd_close(batch->fds[i]);
        heap_free(batch);
      } else {
        complete::BrokerBatch broker_batch;
        int claimed = proxy_base != nullptr
                          ? complete::broker_claim_key(proxy_base,
                                                       &broker_batch)
                          : complete::broker_claim(fd, &broker_batch);
        if (claimed > 0) {
          msg->msg_flags |= MSG_CTRUNC;
          for (int i = 0; i < broker_batch.count; ++i)
            fd_close(broker_batch.fds[i]);
        }
      }
      heap_free(proxy_base);
    }
  }
  heap_free(buf);
  return rc;
}

/* --- select / poll --------------------------------------------------- */

/* Winsock select over the socket fds in the three sets; non-socket
 * fds (files, directories, debug output, /dev/null-like stdin) are
 * always ready in the requested direction, as POSIX regular files
 * are for poll.  When any non-socket fd is present the socket side
 * is only polled (zero timeout) and the call returns immediately.
 *
 * The device ws2 fd_set holds WINCE_FD_SETSIZE (64) sockets per
 * set, while the fd table holds 1024 fds.  Sets within the device
 * limit keep the single blocking ws2 select.  Larger sets are
 * polled in 64-socket chunks with a zero ws2 timeout, sleeping
 * briefly between passes until something is ready or the caller's
 * timeout expires -- silently dropping sockets past the 64th (the
 * old behaviour, reachable only via dup before the fd table grew)
 * would report them never-ready.  Polling granularity is 10 ms. */

static int mark_ready_sockets(int nfds, const fd_set *in, fd_set *out,
                              const WINCE_FD_SET *ws) {
  if (out == nullptr)
    return 0;
  int count = 0;
  for (unsigned i = 0; i < ws->fd_count; ++i) {
    /* Recover fds by matching the SOCKET value; every dup'd fd
     * naming a ready socket is ready. */
    for (int fd = 0; fd < nfds; ++fd) {
      WINCE_SOCKET s;
      if (!FD_ISSET(fd, in) || fd_kind(fd) != FdKind::SOCKET ||
          sock_of(fd, &s) != 0)
        continue;
      if (s == ws->fd_array[i] && !FD_ISSET(fd, out)) {
        FD_SET(fd, out);
        ++count;
      }
    }
  }
  return count;
}

// Readiness of one socket fd for epoll/kqueue in ext.cpp:
// events/revents use POLL* values.  Zero-timeout ws2 select.
int socket_poll_fd(int fd, int events) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return 0x8; // POLLERR
  if (ensure_ws() != 0)
    return 0x8;
  WINCE_FD_SET read_set, write_set, except_set;
  read_set.fd_count = write_set.fd_count = except_set.fd_count = 0;
  if (events & 0x1) { // POLLIN
    read_set.fd_array[0] = s;
    read_set.fd_count = 1;
  }
  if (events & 0x4) { // POLLOUT
    write_set.fd_array[0] = s;
    write_set.fd_count = 1;
  }
  except_set.fd_array[0] = s;
  except_set.fd_count = 1;
  WINCE_TIMEVAL zero{0, 0};
  int rc = __wince_ws2_select(
      0, read_set.fd_count ? &read_set : nullptr,
      write_set.fd_count ? &write_set : nullptr, &except_set, &zero);
  if (rc == WINCE_SOCKET_ERROR || rc == 0)
    return rc == 0 ? 0 : 0x8;
  int revents = 0;
  if (read_set.fd_count != 0)
    revents |= 0x1;
  if (write_set.fd_count != 0)
    revents |= 0x4;
  if (except_set.fd_count != 0)
    revents |= 0x8;
  return revents;
}

// PIPE_FILE readiness for select/poll (spawn pipe proxy ends).
int mark_ready_pipes(int nfds, const fd_set *in_read, const fd_set *in_write,
                     fd_set *readfds, fd_set *writefds) {
  int count = 0;
  for (int fd = 0; fd < nfds; ++fd) {
    if (fd_kind(fd) == FdKind::VIRTUAL_CONSOLE) {
      int want = (FD_ISSET(fd, in_read) ? 1 : 0) |
                 (FD_ISSET(fd, in_write) ? 2 : 0);
      int ready = __wince_console_ready_fd != nullptr
                      ? __wince_console_ready_fd(fd, want)
                      : (want & 2);
      if ((ready & 1) && readfds != nullptr && !FD_ISSET(fd, readfds)) {
        FD_SET(fd, readfds);
        ++count;
      }
      if ((ready & 2) && writefds != nullptr && !FD_ISSET(fd, writefds)) {
        FD_SET(fd, writefds);
        ++count;
      }
      continue;
    }
    if (fd_kind(fd) != FdKind::PIPE_FILE)
      continue;
    if (FD_ISSET(fd, in_read) && readfds != nullptr &&
        !FD_ISSET(fd, readfds) && fd_pipe_ready(fd, false)) {
      FD_SET(fd, readfds);
      ++count;
    }
    if (FD_ISSET(fd, in_write) && writefds != nullptr &&
        !FD_ISSET(fd, writefds) && fd_pipe_ready(fd, true)) {
      FD_SET(fd, writefds);
      ++count;
    }
  }
  return count;
}

int sock_select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds,
           struct timeval *timeout) {
  if (nfds < 0 || nfds > FD_SETSIZE) {
    libc_errno = EINVAL;
    return -1;
  }
  fd_set in_read, in_write, in_except;
  FD_ZERO(&in_read);
  FD_ZERO(&in_write);
  FD_ZERO(&in_except);
  if (readfds != nullptr)
    in_read = *readfds;
  if (writefds != nullptr)
    in_write = *writefds;
  if (exceptfds != nullptr)
    in_except = *exceptfds;
  const fd_set *in[3] = {&in_read, &in_write, &in_except};
  fd_set *out[3] = {readfds, writefds, exceptfds};

  int nonsocket_ready = 0;
  int ext_want = 0;
  int pipe_want = 0;
  int socket_want[3] = {0, 0, 0};
  for (int fd = 0; fd < nfds; ++fd) {
    int want[3] = {FD_ISSET(fd, &in_read), FD_ISSET(fd, &in_write),
                   FD_ISSET(fd, &in_except)};
    if (!want[0] && !want[1] && !want[2])
      continue;
    FdKind kind = fd_kind(fd);
    if (kind == FdKind::FREE) {
      libc_errno = EBADF;
      return -1;
    }
    if (kind == FdKind::EXT) {
      ext_want = 1;
      continue;
    }
    if (kind == FdKind::PIPE_FILE || kind == FdKind::VIRTUAL_CONSOLE) {
      // Spawn pipe proxy end / virtual console: readiness is
      // file growth / queued input, checked in the polling path.
      pipe_want = 1;
      continue;
    }
    if (kind != FdKind::SOCKET) {
      nonsocket_ready = 1;
      continue;
    }
    for (int side = 0; side < 3; ++side)
      socket_want[side] += want[side] != 0;
  }
  int have_sockets = socket_want[0] + socket_want[1] + socket_want[2] > 0;
  if (have_sockets && ensure_ws() != 0)
    return -1;

  if (!have_sockets && !nonsocket_ready && !ext_want && !pipe_want) {
    /* Pure sleep (nfds == 0 or empty sets). */
    if (timeout == nullptr) {
      for (;;)
        Sleep(3600000);
    }
    int64_t ms = (int64_t)timeout->tv_sec * 1000 + timeout->tv_usec / 1000;
    if (ms > 0)
      Sleep((DWORD)(ms > 0xFFFFFFFE ? 0xFFFFFFFE : ms));
  }

  for (int side = 0; side < 3; ++side)
    if (out[side] != nullptr)
      FD_ZERO(out[side]);
  int count = 0;
  /* Non-socket fds: ready in every requested direction except the
   * exception set. */
  for (int fd = 0; fd < nfds; ++fd) {
    FdKind kind = fd_kind(fd);
    if (kind == FdKind::SOCKET || kind == FdKind::FREE ||
        kind == FdKind::EXT || kind == FdKind::PIPE_FILE ||
        kind == FdKind::VIRTUAL_CONSOLE)
      continue;
    if (FD_ISSET(fd, &in_read) && readfds != nullptr) {
      FD_SET(fd, readfds);
      ++count;
    }
    if (FD_ISSET(fd, &in_write) && writefds != nullptr) {
      FD_SET(fd, writefds);
      ++count;
    }
  }
  if (!have_sockets && !ext_want && !pipe_want)
    return count;
  if (count > 0 && nonsocket_ready)
    return count; // a regular file is ready now; do not block

  int fits_device = socket_want[0] <= WINCE_FD_SETSIZE &&
                    socket_want[1] <= WINCE_FD_SETSIZE &&
                    socket_want[2] <= WINCE_FD_SETSIZE;
  if (fits_device && !nonsocket_ready && !ext_want && !pipe_want) {
    /* Fast path: one blocking ws2 select, as before. */
    WINCE_FD_SET ws[3];
    for (int side = 0; side < 3; ++side) {
      ws[side].fd_count = 0;
      for (int fd = 0; fd < nfds; ++fd) {
        WINCE_SOCKET s;
        if (!FD_ISSET(fd, in[side]) ||
            fd_kind(fd) != FdKind::SOCKET || sock_of(fd, &s) != 0)
          continue;
        ws[side].fd_array[ws[side].fd_count++] = s;
      }
    }
    // Convert to the device timeval (two 32-bit longs); the
    // public struct timeval has a 64-bit tv_sec and must not be
    // passed through (libc-min did, which made the device read
    // tv_usec from the high word of tv_sec).
    WINCE_TIMEVAL dev_timeout;
    const WINCE_TIMEVAL *dev_timeout_ptr = nullptr;
    if (timeout != nullptr) {
      dev_timeout.tv_sec = timeout->tv_sec > 0x7fffffffLL
                               ? 0x7fffffff
                               : static_cast<int32_t>(timeout->tv_sec);
      dev_timeout.tv_usec = static_cast<int32_t>(timeout->tv_usec);
      dev_timeout_ptr = &dev_timeout;
    }
    int rc = __wince_ws2_select(0, ws[0].fd_count ? &ws[0] : nullptr,
                                ws[1].fd_count ? &ws[1] : nullptr,
                                ws[2].fd_count ? &ws[2] : nullptr,
                                dev_timeout_ptr);
    if (rc == WINCE_SOCKET_ERROR)
      return fail_wsa();
    for (int side = 0; side < 3; ++side)
      count += mark_ready_sockets(nfds, in[side], out[side], &ws[side]);
    return count;
  }

  /* Polling path: chunk each side into device-sized ws2 sets.
   * One pass when a non-socket fd is already ready (the call must
   * not block); otherwise repeat until ready or timeout.  A nullptr
   * timeout waits forever, as POSIX requires. */
  int64_t budget_ms = -1;
  if (timeout != nullptr)
    budget_ms = (int64_t)timeout->tv_sec * 1000 + timeout->tv_usec / 1000;
  DWORD start_tick = GetTickCount();
  for (;;) {
    if (pipe_want)
      count += mark_ready_pipes(nfds, &in_read, &in_write, readfds, writefds);
    if (ext_want && __wince_ext_ready_fd != nullptr) {
      for (int fd = 0; fd < nfds; ++fd) {
        if (fd_kind(fd) != FdKind::EXT)
          continue;
        int want = (FD_ISSET(fd, &in_read) ? 1 : 0) |
                   (FD_ISSET(fd, &in_write) ? 2 : 0) |
                   (FD_ISSET(fd, &in_except) ? 4 : 0);
        if (want == 0)
          continue;
        int ready = __wince_ext_ready_fd(fd, want);
        if ((ready & 1) && readfds != nullptr && !FD_ISSET(fd, readfds)) {
          FD_SET(fd, readfds);
          ++count;
        }
        if ((ready & 2) && writefds != nullptr &&
            !FD_ISSET(fd, writefds)) {
          FD_SET(fd, writefds);
          ++count;
        }
        if ((ready & 4) && exceptfds != nullptr &&
            !FD_ISSET(fd, exceptfds)) {
          FD_SET(fd, exceptfds);
          ++count;
        }
      }
    }
    for (int side = 0; side < 3; ++side) {
      int fd = 0;
      while (fd < nfds) {
        WINCE_FD_SET ws;
        ws.fd_count = 0;
        while (fd < nfds && ws.fd_count < WINCE_FD_SETSIZE) {
          WINCE_SOCKET s;
          if (FD_ISSET(fd, in[side]) &&
              fd_kind(fd) == FdKind::SOCKET &&
              sock_of(fd, &s) == 0)
            ws.fd_array[ws.fd_count++] = s;
          ++fd;
        }
        if (ws.fd_count == 0)
          continue;
        WINCE_TIMEVAL zero = {0, 0};
        WINCE_FD_SET *sets[3] = {nullptr, nullptr, nullptr};
        sets[side] = &ws;
        int rc = __wince_ws2_select(0, sets[0], sets[1], sets[2], &zero);
        if (rc == WINCE_SOCKET_ERROR)
          return fail_wsa();
        count += mark_ready_sockets(nfds, in[side], out[side], &ws);
      }
    }
    if (count > 0 || nonsocket_ready)
      return count;
    if (budget_ms >= 0) {
      int64_t elapsed = (int64_t)(uint32_t)(GetTickCount() - start_tick);
      if (elapsed >= budget_ms)
        return count;
      int64_t remain = budget_ms - elapsed;
      Sleep((DWORD)(remain < 10 ? remain : 10));
    } else {
      Sleep(10);
    }
  }
}

int sock_pselect(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds,
            const struct timespec *timeout, const sigset_t *sigmask) {
  (void)sigmask; /* no signals to mask */
  if (timeout == nullptr)
    return sock_select(nfds, readfds, writefds, exceptfds, nullptr);
  struct timeval tv;
  tv.tv_sec = timeout->tv_sec;
  tv.tv_usec = timeout->tv_nsec / 1000;
  return sock_select(nfds, readfds, writefds, exceptfds, &tv);
}

int sock_poll(struct pollfd *fds, nfds_t nfds, int timeout) {
  // Like Linux, an nfds beyond any possible fd table is EINVAL,
  // checked before touching the array.
  if (nfds > 1024 * 1024) {
    libc_errno = EINVAL;
    return -1;
  }
  if (nfds > 0 && fds == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  fd_set readfds, writefds, exceptfds;
  FD_ZERO(&readfds);
  FD_ZERO(&writefds);
  FD_ZERO(&exceptfds);
  int maxfd = -1;
  int have_nval = 0;
  for (nfds_t i = 0; i < nfds; ++i) {
    fds[i].revents = 0;
    if (fds[i].fd < 0)
      continue; /* POSIX: negative fd is ignored */
    if (fd_kind(fds[i].fd) == FdKind::FREE ||
        fds[i].fd >= FD_SETSIZE) {
      fds[i].revents = POLLNVAL;
      have_nval = 1;
      continue;
    }
    if (fds[i].events & (POLLIN | POLLRDNORM | POLLRDBAND))
      FD_SET(fds[i].fd, &readfds);
    if (fds[i].events & (POLLOUT | POLLWRNORM | POLLWRBAND))
      FD_SET(fds[i].fd, &writefds);
    if (fds[i].events & POLLPRI)
      FD_SET(fds[i].fd, &exceptfds);
    /* POLLERR/POLLHUP are always reported, so watch exceptions. */
    FD_SET(fds[i].fd, &exceptfds);
    if (fds[i].fd > maxfd)
      maxfd = fds[i].fd;
  }
  struct timeval tv;
  struct timeval *tvp = nullptr;
  if (have_nval || timeout == 0) {
    tv.tv_sec = 0;
    tv.tv_usec = 0;
    tvp = &tv;
  } else if (timeout > 0) {
    tv.tv_sec = timeout / 1000;
    tv.tv_usec = (timeout % 1000) * 1000;
    tvp = &tv;
  }
  int rc = sock_select(maxfd + 1, &readfds, &writefds, &exceptfds, tvp);
  if (rc < 0)
    return -1;
  int count = 0;
  for (nfds_t i = 0; i < nfds; ++i) {
    if (fds[i].fd < 0)
      continue;
    if (fds[i].revents & POLLNVAL) {
      ++count;
      continue;
    }
    short revents = 0;
    if (FD_ISSET(fds[i].fd, &readfds))
      revents |= (short)(POLLIN | (fds[i].events & POLLRDNORM));
    if (FD_ISSET(fds[i].fd, &writefds))
      revents |= (short)(POLLOUT | (fds[i].events & POLLWRNORM));
    if (FD_ISSET(fds[i].fd, &exceptfds))
      revents |= (short)(POLLERR | (fds[i].events & POLLPRI));
    fds[i].revents = revents;
    if (revents != 0)
      ++count;
  }
  return count;
}

int sock_ppoll(struct pollfd *fds, nfds_t nfds, const struct timespec *timeout,
          const sigset_t *sigmask) {
  (void)sigmask;
  if (timeout == nullptr)
    return sock_poll(fds, nfds, -1);
  int64_t ms = (int64_t)timeout->tv_sec * 1000 +
               (timeout->tv_nsec + 999999) / 1000000;
  if (ms > 2147483647LL)
    ms = 2147483647LL;
  return sock_poll(fds, nfds, (int)ms);
}

/* --- name resolution ------------------------------------------------- */


struct service_entry {
  const char *name;
  uint16_t port; /* host byte order */
  const char *proto;
};

/* Tiny well-known table so numeric-service-free loopback code works
 * with no resolver database; anything else goes to the device. */
static const struct service_entry services[] = {
    {"ftp", 21, "tcp"},    {"ssh", 22, "tcp"},   {"telnet", 23, "tcp"},
    {"smtp", 25, "tcp"},   {"domain", 53, "udp"}, {"domain", 53, "tcp"},
    {"http", 80, "tcp"},   {"pop3", 110, "tcp"}, {"imap", 143, "tcp"},
    {"https", 443, "tcp"},
};

static int parse_service_port(const char *service, uint16_t *port_out) {
  if (service == nullptr) {
    *port_out = 0;
    return 1;
  }
  if (*service >= '0' && *service <= '9') {
    unsigned long val = 0;
    for (const char *p = service; *p != '\0'; ++p) {
      if (*p < '0' || *p > '9')
        return 0;
      val = val * 10 + static_cast<unsigned long>(*p - '0');
      if (val > 65535)
        return 0;
    }
    *port_out = static_cast<uint16_t>(val);
    return 1;
  }
  for (size_t i = 0; i < sizeof(services) / sizeof(services[0]); ++i)
    if (str_eq(service, services[i].name)) {
      *port_out = services[i].port;
      return 1;
    }
  return 0;
}

static struct addrinfo *make_addrinfo(int flags, int family, int socktype,
                                      int protocol, const void *addr,
                                      socklen_t addrlen,
                                      const char *canonname) {
  auto *ai = static_cast<struct addrinfo *>(calloc_zero(sizeof(struct addrinfo)));
  if (ai == nullptr)
    return nullptr;
  ai->ai_flags = flags;
  ai->ai_family = family;
  ai->ai_socktype = socktype;
  ai->ai_protocol = protocol;
  ai->ai_addrlen = addrlen;
  if (addr != nullptr && addrlen != 0) {
    ai->ai_addr = (struct sockaddr *)heap_alloc(addrlen);
    if (ai->ai_addr == nullptr) {
      heap_free(ai);
      return nullptr;
    }
    inline_memcpy(ai->ai_addr, addr, addrlen);
  }
  if (canonname != nullptr) {
    ai->ai_canonname = str_dup(canonname);
    if (ai->ai_canonname == nullptr) {
      heap_free(ai->ai_addr);
      heap_free(ai);
      return nullptr;
    }
  }
  return ai;
}

void sock_freeaddrinfo(struct addrinfo *res) {
  while (res != nullptr) {
    struct addrinfo *next = res->ai_next;
    heap_free(res->ai_addr);
    heap_free(res->ai_canonname);
    heap_free(res);
    res = next;
  }
}

/* Append one entry per requested socktype (STREAM/TCP and/or
 * DGRAM/UDP when the hint leaves it open).  Returns 0, or -1 on OOM
 * with the partial list still linked through *head. */
static int append_socktypes(struct addrinfo **head, struct addrinfo **tail,
                            int flags, int family, int want_socktype,
                            int want_protocol, const void *addr,
                            socklen_t addrlen, const char *canonname) {
  static const struct {
    int socktype;
    int protocol;
  } kinds[2] = {{SOCK_STREAM, IPPROTO_TCP}, {SOCK_DGRAM, IPPROTO_UDP}};
  for (int i = 0; i < 2; ++i) {
    if (want_socktype != 0 && want_socktype != kinds[i].socktype)
      continue;
    if (want_protocol != 0 && want_protocol != kinds[i].protocol)
      continue;
    struct addrinfo *ai =
        make_addrinfo(flags, family, kinds[i].socktype, kinds[i].protocol,
                      addr, addrlen, canonname);
    if (ai == nullptr)
      return -1;
    if (*tail != nullptr)
      (*tail)->ai_next = ai;
    else
      *head = ai;
    *tail = ai;
  }
  return 0;
}

/* Local synthesis for numeric nodes, "localhost" and nullptr nodes.
 * Returns 1 when *res was filled, 0 when this is not a local case
 * (caller should ask the device), or an EAI_* code (< 0). */
static int getaddrinfo_local(const char *node, const char *service,
                             int flags, int family, int socktype,
                             int protocol, struct addrinfo **res) {
  uint16_t port;
  if (!parse_service_port(service, &port))
    return 0; /* named service we do not know: ask the device */
  if (flags & AI_NUMERICSERV) {
    if (service != nullptr && !(*service >= '0' && *service <= '9'))
      return EAI_SERVICE;
  }
  struct addrinfo *head = nullptr, *tail = nullptr;
  const char *canonname = nullptr;
  int want_v4 = family == AF_UNSPEC || family == AF_INET;
  int want_v6 = family == AF_UNSPEC || family == AF_INET6;

  if (node == nullptr) {
    /* AI_PASSIVE: wildcard; otherwise loopback (POSIX). */
    if (want_v4) {
      struct sockaddr_in sin;
      mem_set(&sin, 0, sizeof(sin));
      sin.sin_family = AF_INET;
      sin.sin_port = bswap16(port);
      sin.sin_addr.s_addr =
          (flags & AI_PASSIVE) ? INADDR_ANY : bswap32(INADDR_LOOPBACK);
      if (append_socktypes(&head, &tail, flags, AF_INET, socktype, protocol,
                           &sin, sizeof(sin), nullptr) != 0)
        goto oom;
    }
    if (want_v6) {
      struct sockaddr_in6 sin6;
      mem_set(&sin6, 0, sizeof(sin6));
      sin6.sin6_family = AF_INET6;
      sin6.sin6_port = bswap16(port);
      if (!(flags & AI_PASSIVE))
        sin6.sin6_addr.s6_addr[15] = 1; /* ::1, rest zeroed */
      if (append_socktypes(&head, &tail, flags, AF_INET6, socktype,
                           protocol, &sin6, sizeof(sin6), nullptr) != 0)
        goto oom;
    }
  } else {
    uint8_t v4[4], v6[16];
    int is_v4 = net::ipv4_from_str(node, v4);
    int is_v6 = !is_v4 && net::ipv6_from_str(node, v6);
    int is_localhost = str_eq(node, "localhost");
    if (!is_v4 && !is_v6 && !is_localhost)
      return 0; /* real name: ask the device */
    if (is_localhost && (flags & AI_CANONNAME))
      canonname = "localhost";
    if (is_v4 || (is_localhost && want_v4)) {
      if (!want_v4)
        return EAI_FAMILY;
      struct sockaddr_in sin;
      mem_set(&sin, 0, sizeof(sin));
      sin.sin_family = AF_INET;
      sin.sin_port = bswap16(port);
      if (is_v4)
        inline_memcpy(&sin.sin_addr, v4, 4);
      else
        sin.sin_addr.s_addr = bswap32(INADDR_LOOPBACK);
      if (append_socktypes(&head, &tail, flags, AF_INET, socktype, protocol,
                           &sin, sizeof(sin), canonname) != 0)
        goto oom;
    }
    if (is_v6 || (is_localhost && want_v6 && family == AF_INET6)) {
      if (!want_v6)
        return EAI_FAMILY;
      struct sockaddr_in6 sin6;
      mem_set(&sin6, 0, sizeof(sin6));
      sin6.sin6_family = AF_INET6;
      sin6.sin6_port = bswap16(port);
      if (is_v6)
        inline_memcpy(&sin6.sin6_addr, v6, 16);
      else
        sin6.sin6_addr.s6_addr[15] = 1; /* ::1, rest zeroed */
      if (append_socktypes(&head, &tail, flags, AF_INET6, socktype,
                           protocol, &sin6, sizeof(sin6), canonname) != 0)
        goto oom;
    }
    /* localhost + AF_UNSPEC deliberately yields IPv4 only: loopback
     * IPv6 availability on the device is unmeasured, and callers
     * that ask for AF_INET6 explicitly still get ::1. */
  }
  if (head == nullptr)
    return EAI_SOCKTYPE;
  *res = head;
  return 1;
oom:
  sock_freeaddrinfo(head);
  return EAI_MEMORY;
}

static int eai_from_wsa(int wsa) {
  switch (wsa) {
  case 11001: /* WSAHOST_NOT_FOUND */
  case 11004: /* WSANO_DATA */
    return EAI_NONAME;
  case 11002: /* WSATRY_AGAIN */
    return EAI_AGAIN;
  case 10047: /* WSAEAFNOSUPPORT */
    return EAI_FAMILY;
  case 10044: /* WSAESOCKTNOSUPPORT */
  case 10043: /* WSAEPROTONOSUPPORT */
    return EAI_SOCKTYPE;
  case 10109: /* WSATYPE_NOT_FOUND */
    return EAI_SERVICE;
  case 10022: /* WSAEINVAL */
    return EAI_BADFLAGS;
  default:
    return EAI_FAIL;
  }
}

int sock_getaddrinfo(const char *node, const char *service,
                const struct addrinfo *hints, struct addrinfo **res) {
  if (res == nullptr)
    return EAI_BADFLAGS;
  *res = nullptr;
  if (node == nullptr && service == nullptr)
    return EAI_NONAME;
  int flags = 0, family = AF_UNSPEC, socktype = 0, protocol = 0;
  if (hints != nullptr) {
    flags = hints->ai_flags;
    family = hints->ai_family;
    socktype = hints->ai_socktype;
    protocol = hints->ai_protocol;
  }
  if (family != AF_UNSPEC && family != AF_INET && family != AF_INET6)
    return EAI_FAMILY;
  if (socktype != 0 && socktype != SOCK_STREAM && socktype != SOCK_DGRAM &&
      socktype != SOCK_RAW)
    return EAI_SOCKTYPE;

  int local = getaddrinfo_local(node, service, flags, family, socktype,
                                protocol, res);
  if (local != 0)
    return local > 0 ? 0 : local;
  if (flags & AI_NUMERICHOST)
    return EAI_NONAME;

  if (ensure_ws() != 0)
    return EAI_SYSTEM;
  WINCE_ADDRINFO dev_hints;
  mem_set(&dev_hints, 0, sizeof(dev_hints));
  dev_hints.ai_flags = flags;
  dev_hints.ai_family = family;
  dev_hints.ai_socktype = socktype;
  dev_hints.ai_protocol = protocol;
  WINCE_ADDRINFO *dev_res = nullptr;
  int rc = __wince_ws2_getaddrinfo(node, service, &dev_hints, &dev_res);
  if (rc != 0) {
    libc_errno = errno_from_wsa(rc);
    return eai_from_wsa(rc);
  }
  /* Translate the device list into our layout (see header comment). */
  struct addrinfo *head = nullptr, *tail = nullptr;
  for (WINCE_ADDRINFO *dev = dev_res; dev != nullptr; dev = dev->ai_next) {
    struct addrinfo *ai = make_addrinfo(
        dev->ai_flags, dev->ai_family, dev->ai_socktype, dev->ai_protocol,
        dev->ai_addr, (socklen_t)dev->ai_addrlen,
        (flags & AI_CANONNAME) ? dev->ai_canonname : nullptr);
    if (ai == nullptr) {
      sock_freeaddrinfo(head);
      __wince_ws2_freeaddrinfo(dev_res);
      return EAI_MEMORY;
    }
    if (tail != nullptr)
      tail->ai_next = ai;
    else
      head = ai;
    tail = ai;
  }
  __wince_ws2_freeaddrinfo(dev_res);
  if (head == nullptr)
    return EAI_NONAME;
  *res = head;
  return 0;
}

const char *sock_gai_strerror(int errcode) {
  switch (errcode) {
  case 0:
    return "Success";
  case EAI_BADFLAGS:
    return "Bad value for ai_flags";
  case EAI_NONAME:
    return "Name or service not known";
  case EAI_AGAIN:
    return "Temporary failure in name resolution";
  case EAI_FAIL:
    return "Non-recoverable failure in name resolution";
  case EAI_FAMILY:
    return "Address family not supported";
  case EAI_SOCKTYPE:
    return "Socket type not supported";
  case EAI_SERVICE:
    return "Service not supported for socket type";
  case EAI_MEMORY:
    return "Memory allocation failure";
  case EAI_SYSTEM:
    return "System error";
  case EAI_OVERFLOW:
    return "Argument buffer overflow";
  default:
    return "Unknown error";
  }
}

int sock_getnameinfo(const struct sockaddr *addr, socklen_t addrlen, char *host,
                socklen_t hostlen, char *serv, socklen_t servlen,
                int flags) {
  if (addr == nullptr || addrlen < sizeof(sa_family_t))
    return EAI_BADFLAGS;
  if (addr->sa_family != AF_INET && addr->sa_family != AF_INET6)
    return EAI_FAMILY;
  int want_numeric = (flags & NI_NUMERICHOST) && (flags & NI_NUMERICSERV);
  if (!want_numeric && ensure_ws() == 0) {
    int rc = __wince_ws2_getnameinfo(addr, (int)addrlen, host, (int)hostlen,
                                     serv, (int)servlen, flags);
    if (rc == 0)
      return 0;
    if (flags & NI_NAMEREQD)
      return eai_from_wsa(rc);
    /* Fall through to numeric formatting. */
  } else if (flags & NI_NAMEREQD) {
    return EAI_NONAME;
  }
  if (host != nullptr && hostlen > 0) {
    char text[INET6_ADDRSTRLEN];
    const void *src = addr->sa_family == AF_INET
                          ? (const void *)&((const struct sockaddr_in *)addr)
                                ->sin_addr
                          : (const void *)&((const struct sockaddr_in6 *)addr)
                                ->sin6_addr;
    if (!format_addr(addr->sa_family, src, text, sizeof(text)))
      return EAI_FAMILY;
    if (str_len(text) + 1 > hostlen)
      return EAI_OVERFLOW;
    str_copy(host, text);
  }
  if (serv != nullptr && servlen > 0) {
    uint16_t port = addr->sa_family == AF_INET
                        ? bswap16(((const struct sockaddr_in *)addr)->sin_port)
                        : bswap16(((const struct sockaddr_in6 *)addr)->sin6_port);
    char text[8];
    char *w = text;
    append_uint(&w, text + sizeof(text), port, 0);
    if (str_len(text) + 1 > servlen)
      return EAI_OVERFLOW;
    str_copy(serv, text);
  }
  return 0;
}

int sock_gethostname(char *name, size_t len) {
  if (name == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  if (len == 0) {
    libc_errno = ENAMETOOLONG;
    return -1;
  }
  // A hostname set through sethostname (posix2 UTS state, or the
  // ext fallback when posix2 is not linked) wins over the device
  // name ws2 reports; this matches ext::gethostname_impl/uname.
  const char *ns_name = nullptr;
  if (__wince_posix2_hostname != nullptr)
    ns_name = __wince_posix2_hostname();
  if (ns_name == nullptr && __wince_ext_hostname != nullptr)
    ns_name = __wince_ext_hostname();
  if (ns_name != nullptr) {
    size_t n = str_len(ns_name);
    if (n >= len) {
      libc_errno = ENAMETOOLONG;
      return -1;
    }
    for (size_t i = 0; i <= n; ++i)
      name[i] = ns_name[i];
    return 0;
  }
  if (ensure_ws() != 0)
    return -1;
  char tmp[256];
  if (__wince_ws2_gethostname(tmp, (int)sizeof(tmp)) == WINCE_SOCKET_ERROR)
    return fail_wsa();
  tmp[sizeof(tmp) - 1] = '\0';
  size_t n = 0;
  while (tmp[n] != '\0')
    ++n;
  if (n >= len) {
    libc_errno = ENAMETOOLONG;
    return -1;
  }
  for (size_t i = 0; i <= n; ++i)
    name[i] = tmp[i];
  return 0;
}

/* Legacy hostent/servent over getaddrinfo + the service table. */

static thread_local struct hostent hostent_storage;
static thread_local char hostent_name[256];
static thread_local char *hostent_aliases[1];
static thread_local char *hostent_addr_list[2];
static thread_local struct in_addr hostent_addr;

struct hostent *sock_gethostbyname(const char *name) {
  if (name == nullptr) {
    h_errno = HOST_NOT_FOUND;
    return nullptr;
  }
  struct addrinfo hints;
  mem_set(&hints, 0, sizeof(hints));
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo *res = nullptr;
  int rc = sock_getaddrinfo(name, nullptr, &hints, &res);
  if (rc != 0 || res == nullptr) {
    h_errno = rc == EAI_AGAIN ? TRY_AGAIN : HOST_NOT_FOUND;
    return nullptr;
  }
  hostent_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
  sock_freeaddrinfo(res);
  size_t name_len = str_len(name);
  if (name_len >= sizeof(hostent_name))
    name_len = sizeof(hostent_name) - 1;
  inline_memcpy(hostent_name, name, name_len);
  hostent_name[name_len] = '\0';
  hostent_aliases[0] = nullptr;
  hostent_addr_list[0] = (char *)&hostent_addr;
  hostent_addr_list[1] = nullptr;
  hostent_storage.h_name = hostent_name;
  hostent_storage.h_aliases = hostent_aliases;
  hostent_storage.h_addrtype = AF_INET;
  hostent_storage.h_length = 4;
  hostent_storage.h_addr_list = hostent_addr_list;
  return &hostent_storage;
}

struct hostent *sock_gethostbyaddr(const void *addr, socklen_t len, int type) {
  if (addr == nullptr || type != AF_INET || len < 4) {
    h_errno = NO_DATA;
    return nullptr;
  }
  inline_memcpy(&hostent_addr, addr, 4);
  format_addr(AF_INET, addr, hostent_name, sizeof(hostent_name));
  hostent_aliases[0] = nullptr;
  hostent_addr_list[0] = (char *)&hostent_addr;
  hostent_addr_list[1] = nullptr;
  hostent_storage.h_name = hostent_name;
  hostent_storage.h_aliases = hostent_aliases;
  hostent_storage.h_addrtype = AF_INET;
  hostent_storage.h_length = 4;
  hostent_storage.h_addr_list = hostent_addr_list;
  return &hostent_storage;
}

const char *sock_hstrerror(int err) {
  switch (err) {
  case 0:
    return "Resolver error 0 (no error)";
  case HOST_NOT_FOUND:
    return "Unknown host";
  case TRY_AGAIN:
    return "Host name lookup failure";
  case NO_RECOVERY:
    return "Unknown server error";
  case NO_DATA:
    return "No address associated with name";
  default:
    return "Unknown resolver error";
  }
}

static thread_local struct servent servent_storage;
static thread_local char servent_name[64];
static thread_local char servent_proto[8];
static thread_local char *servent_aliases[1];

static struct servent *fill_servent(const char *name, uint16_t port,
                                    const char *proto) {
  size_t name_len = str_len(name);
  if (name_len >= sizeof(servent_name))
    name_len = sizeof(servent_name) - 1;
  inline_memcpy(servent_name, name, name_len);
  servent_name[name_len] = '\0';
  const char *p = proto != nullptr ? proto : "tcp";
  size_t proto_len = str_len(p);
  if (proto_len >= sizeof(servent_proto))
    proto_len = sizeof(servent_proto) - 1;
  inline_memcpy(servent_proto, p, proto_len);
  servent_proto[proto_len] = '\0';
  servent_aliases[0] = nullptr;
  servent_storage.s_name = servent_name;
  servent_storage.s_aliases = servent_aliases;
  servent_storage.s_port = bswap16(port);
  servent_storage.s_proto = servent_proto;
  return &servent_storage;
}

struct servent *sock_getservbyname(const char *name, const char *proto) {
  if (name == nullptr)
    return nullptr;
  for (size_t i = 0; i < sizeof(services) / sizeof(services[0]); ++i)
    if (str_eq(name, services[i].name) &&
        (proto == nullptr || str_eq(proto, services[i].proto)))
      return fill_servent(services[i].name, services[i].port,
                          services[i].proto);
  uint16_t port;
  if (parse_service_port(name, &port) && *name >= '0' && *name <= '9')
    return fill_servent(name, port, proto);
  return nullptr;
}

struct servent *sock_getservbyport(int port, const char *proto) {
  uint16_t host_port = bswap16((uint16_t)port);
  for (size_t i = 0; i < sizeof(services) / sizeof(services[0]); ++i)
    if (services[i].port == host_port &&
        (proto == nullptr || str_eq(proto, services[i].proto)))
      return fill_servent(services[i].name, services[i].port,
                          services[i].proto);
  return nullptr;
}

/* --- socketpair / pipe over loopback TCP ----------------------------- */

int sock_socketpair(int domain, int type, int protocol, int sv[2]) {
  (void)protocol;
  if (sv == nullptr) {
    libc_errno = EFAULT;
    return -1;
  }
  if (domain != AF_INET && domain != AF_UNSPEC && domain != AF_UNIX) {
    libc_errno = EAFNOSUPPORT;
    return -1;
  }
  int nonblock = (type & SOCK_NONBLOCK) != 0;
  int base_type = type & ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
  if (base_type == SOCK_DGRAM) {
    // Connected UDP loopback pair.
    int a = sock_socket(AF_INET, SOCK_DGRAM, 0);
    if (a < 0)
      return -1;
    int b = sock_socket(AF_INET, SOCK_DGRAM, 0);
    if (b < 0) {
      fd_close(a);
      return -1;
    }
    struct sockaddr_in addr_a{}, addr_b{};
    addr_a.sin_family = AF_INET;
    addr_a.sin_addr.s_addr = bswap32(INADDR_LOOPBACK);
    addr_b = addr_a;
    socklen_t len_a = sizeof(addr_a), len_b = sizeof(addr_b);
    bool ok = sock_bind(a, (struct sockaddr *)&addr_a, sizeof(addr_a)) == 0 &&
              sock_bind(b, (struct sockaddr *)&addr_b, sizeof(addr_b)) == 0 &&
              sock_getsockname(a, (struct sockaddr *)&addr_a, &len_a) == 0 &&
              sock_getsockname(b, (struct sockaddr *)&addr_b, &len_b) == 0 &&
              sock_connect(a, (struct sockaddr *)&addr_b, sizeof(addr_b)) ==
                  0 &&
              sock_connect(b, (struct sockaddr *)&addr_a, sizeof(addr_a)) ==
                  0;
    if (!ok) {
      int saved = libc_errno;
      fd_close(a);
      fd_close(b);
      libc_errno = saved;
      return -1;
    }
    WINCE_SOCKET sa = 0, sb = 0;
    sock_of(a, &sa);
    sock_of(b, &sb);
    unix_pair(sa, sb);
    sock_states_acquire();
    WINCE_SOCKET pair_socks[2] = {sa, sb};
    for (WINCE_SOCKET one : pair_socks) {
      struct sock_state *st = sock_state_of(one, 1);
      if (st != nullptr) {
        st->family = domain == AF_UNIX ? AF_UNIX : AF_INET;
        st->type = SOCK_DGRAM;
        st->connected = true;
      }
    }
    sock_states_release();
    if (nonblock) {
      fd_setfl(a, O_NONBLOCK_V);
      fd_setfl(b, O_NONBLOCK_V);
    }
    sv[0] = a;
    sv[1] = b;
    return 0;
  }
  if (base_type != SOCK_STREAM) {
    libc_errno = EOPNOTSUPP;
    return -1;
  }
  int listener = sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (listener < 0)
    return -1;
  struct sockaddr_in addr;
  mem_set(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = 0;
  addr.sin_addr.s_addr = bswap32(INADDR_LOOPBACK);
  int client = -1, accepted = -1;
  socklen_t addrlen = sizeof(addr);
  if (sock_bind(listener, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
      sock_listen(listener, 1) != 0)
    goto fail;
  if (sock_getsockname(listener, (struct sockaddr *)&addr, &addrlen) != 0)
    goto fail;
  client = sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (client < 0)
    goto fail;
  if (sock_connect(client, (struct sockaddr *)&addr, sizeof(addr)) != 0)
    goto fail;
  accepted = sock_accept(listener, nullptr, nullptr);
  if (accepted < 0)
    goto fail;
  fd_close(listener);
  if (nonblock) {
    fd_setfl(client, O_NONBLOCK_V);
    fd_setfl(accepted, O_NONBLOCK_V);
  }
  {
    WINCE_SOCKET sc = 0, sa2 = 0;
    sock_of(client, &sc);
    sock_of(accepted, &sa2);
    unix_pair(sc, sa2);
    sock_states_acquire();
    WINCE_SOCKET pair_socks[2] = {sc, sa2};
    for (WINCE_SOCKET one : pair_socks) {
      struct sock_state *st = sock_state_of(one, 1);
      if (st != nullptr) {
        st->family = domain == AF_UNIX ? AF_UNIX : AF_INET;
        st->type = SOCK_STREAM;
        st->connected = true;
      }
    }
    sock_states_release();
  }
  sv[0] = client;
  sv[1] = accepted;
  return 0;
fail: {
    int saved = libc_errno;
    if (accepted >= 0)
      fd_close(accepted);
    if (client >= 0)
      fd_close(client);
    fd_close(listener);
    libc_errno = saved;
    return -1;
  }
}

int sock_pipe(int pipefd[2]) {
  /* A loopback socketpair: both ends are bidirectional and there is
   * no SIGPIPE, but the usual wakeup-pipe pattern works, and EOF
   * arrives when the other end closes. */
  return sock_socketpair(AF_INET, SOCK_STREAM, 0, pipefd);
}

int sock_pipe2(int pipefd[2], int flags) {
  if (flags & ~(O_NONBLOCK_V | O_CLOEXEC_V)) {
    libc_errno = EINVAL;
    return -1;
  }
  int type = SOCK_STREAM | ((flags & O_NONBLOCK_V) ? SOCK_NONBLOCK : 0);
  return sock_socketpair(AF_INET, type, 0, pipefd);
}

int sock_pipe_msvc(int pipefd[2], unsigned int psize, int mode) {
  (void)psize; /* loopback socketpair buffer size is not tunable */
  (void)mode;  /* everything is binary */
  return sock_pipe(pipefd);
}

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

// Weak-hook definitions for the fd table, ioctl and startup.
// These are the only symbols the rest of libc references (weakly),
// so a program that never uses sockets links none of this object
// and imports nothing from ws2.dll.
extern "C" {

int64_t __wince_socket_read(uintptr_t sock, void *buf, size_t count,
                            int *error) {
  return LIBC_NAMESPACE::wince::socket_hook_read(
      static_cast<LIBC_NAMESPACE::wince::WINCE_SOCKET>(sock), buf, count,
      error);
}
int64_t __wince_socket_write(uintptr_t sock, const void *buf, size_t count,
                             int *error) {
  return LIBC_NAMESPACE::wince::socket_hook_write(
      static_cast<LIBC_NAMESPACE::wince::WINCE_SOCKET>(sock), buf, count,
      error);
}
int __wince_socket_close(uintptr_t sock) {
  return LIBC_NAMESPACE::wince::socket_hook_close(
      static_cast<LIBC_NAMESPACE::wince::WINCE_SOCKET>(sock));
}
int __wince_socket_set_nonblock(uintptr_t sock, int nonblock) {
  return LIBC_NAMESPACE::wince::socket_hook_set_nonblock(
      static_cast<LIBC_NAMESPACE::wince::WINCE_SOCKET>(sock), nonblock);
}
int __wince_ws2_get_last_error() {
  return __wince_ws2_WSAGetLastError();
}
int __wince_ext_gethostname(char *name, int len) {
  return LIBC_NAMESPACE::wince::sock_gethostname(name, len) == 0 ? 0 : -1;
}
int __wince_socket_poll_fd(int fd, int events) {
  return LIBC_NAMESPACE::wince::socket_poll_fd(fd, events);
}
int __wince_socket_fionread(uintptr_t sock, int *bytes_out) {
  return LIBC_NAMESPACE::wince::socket_hook_fionread(
      static_cast<LIBC_NAMESPACE::wince::WINCE_SOCKET>(sock), bytes_out);
}

// Interface enumeration for getifaddrs (partial.cpp): every IPv4
// address the resolver reports for the device hostname, deduped,
// named eth0.. in resolver order.  Netmask/broadcast are not
// knowable through the measured ws2 surface (no WSAIoctl in the
// verified import set), so netmask is reported as /32 host route
// and broadcast as the address itself for non-loopback entries:
// stated limit, not an invented subnet.
int __wince_socket_ifaddrs(void *out, int cap) {
  struct IfAddrMirror {
    char name[16];
    uint32_t flags;
    uint32_t addr;
    uint32_t netmask;
    uint32_t broadaddr;
  };
  if (out == nullptr || cap <= 0)
    return 0;
  auto *list = static_cast<IfAddrMirror *>(out);
  char host[256];
  if (LIBC_NAMESPACE::wince::sock_gethostname(host, sizeof(host)) != 0)
    return 0;
  struct addrinfo hints {};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_DGRAM;
  struct addrinfo *res = nullptr;
  if (LIBC_NAMESPACE::wince::sock_getaddrinfo(host, nullptr, &hints,
                                              &res) != 0)
    return 0;
  int n = 0;
  for (struct addrinfo *ai = res; ai != nullptr && n < cap;
       ai = ai->ai_next) {
    if (ai->ai_family != AF_INET || ai->ai_addr == nullptr)
      continue;
    const auto *sin =
        reinterpret_cast<const struct sockaddr_in *>(ai->ai_addr);
    uint32_t addr = sin->sin_addr.s_addr;
    if (addr == 0 || addr == 0x0100007f)
      continue; // loopback is partial.cpp's lo entry
    bool dup = false;
    for (int i = 0; i < n; ++i)
      dup = dup || list[i].addr == addr;
    if (dup)
      continue;
    IfAddrMirror &entry = list[n];
    __builtin_memset(&entry, 0, sizeof(entry));
    entry.name[0] = 'e';
    entry.name[1] = 't';
    entry.name[2] = 'h';
    entry.name[3] = static_cast<char>('0' + n);
    entry.name[4] = '\0';
    entry.flags = 0x1 | 0x2 | 0x40; // UP|BROADCAST|RUNNING
    entry.addr = addr;
    entry.netmask = 0xffffffffu;
    entry.broadaddr = addr;
    ++n;
  }
  LIBC_NAMESPACE::wince::sock_freeaddrinfo(res);
  return n;
}

void __wince_socket_fini(void) {
  LIBC_NAMESPACE::wince::socket_hook_fini();
}
// Broker-materialised socket (complete.cpp): record AF_UNIX /
// connected so ancillary data can be sent on it in turn.
void __wince_socket_mark_unix(int fd) {
  using namespace LIBC_NAMESPACE::wince;
  auto sock = fd_socket(fd);
  if (!sock.has_value())
    return;
  sock_states_acquire();
  struct sock_state *st =
      sock_state_of(static_cast<WINCE_SOCKET>(sock.value()), 1);
  if (st != nullptr) {
    st->family = AF_UNIX;
    st->type = 1; // SOCK_STREAM (the splice proxy is a stream)
    st->connected = true;
  }
  sock_states_release();
}

// Spawn pipe proxy (process.cpp): this socket end is being
// inherited by a child as a pipe-file fd over `base`.
// Returns 1 for a connected AF_UNIX end (the descriptor then
// marks the child fd as a unix end), else 0.  Both ends'
// states record the base so sendmsg on either parent end
// brokers ancillary data over the key channel, and recvmsg
// on the parent peer can claim a batch the child did not.
int __wince_socket_proxy_started(uintptr_t sock_value,
                                 const char *base) {
  using namespace LIBC_NAMESPACE::wince;
  int is_unix = 0;
  sock_states_acquire();
  struct sock_state *st =
      sock_state_of(static_cast<WINCE_SOCKET>(sock_value), 0);
  if (st != nullptr && st->family == AF_UNIX && st->connected) {
    is_unix = 1;
    heap_free(st->proxy_base);
    st->proxy_base = str_dup(base);
    if (st->peer_sock != WINCE_INVALID_SOCKET) {
      struct sock_state *peer = sock_state_of(st->peer_sock, 1);
      if (peer != nullptr) {
        heap_free(peer->proxy_base);
        peer->proxy_base = str_dup(base);
      }
    }
  }
  sock_states_release();
  return is_unix;
}

} // extern "C"
