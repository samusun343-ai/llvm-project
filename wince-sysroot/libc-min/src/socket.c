/*===-- socket.c - BSD socket layer over ws2.dll ------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Phase 2c (second half): the BSD socket surface OSS expects, over
 * the device ws2.dll.  Sockets live in the file.c fd table
 * (FD_SOCKET), so read/write/close/dup/dup2/fcntl(O_NONBLOCK)/
 * select/poll all work on them, and stdio fdopen() works too.
 *
 * Device entry points (ordinals confirmed 2026-12-12 against the
 * generated ws2.def, read-only reference; see wince-sysroot/ws2.def
 * and crt/wince_api.h for why the imports are named __wince_ws2_*):
 * WSAStartup @38, WSACleanup @8, WSAGetLastError @17, socket @82,
 * closesocket @49, bind @48, listen @71, accept @47, connect @50,
 * send @77, recv @74, sendto @78, recvfrom @75, shutdown @81,
 * setsockopt @80, getsockopt @63, getsockname @62, getpeername @57,
 * select @76, ioctlsocket @70, getaddrinfo @52, freeaddrinfo @51,
 * getnameinfo @56, gethostname @55.  ws2.dll has 82 exports in all;
 * the rest (WSAAsyncSelect, overlapped I/O, service lookup, ...)
 * are not imported.  Absent from the device and implemented here:
 * inet_pton/inet_ntop, poll/ppoll, gai_strerror, socketpair, pipe.
 * htons/htonl/ntohs/ntohl and the inet_addr family are also local
 * (little-endian byte swaps / parsers; no import needed).
 *
 * Design choices worth knowing:
 *  - WSAStartup runs lazily, once, on the first socket call
 *    (InterlockedCompareExchange state machine; concurrent first
 *    callers spin).  WSACleanup runs from __wince_libc_fini through
 *    a weak hook, after the fd table has closed every socket.
 *  - AF_/SOCK_/SO_/MSG_ values are the Winsock ones (POSIX does
 *    not fix them), so options pass through; the exceptions
 *    (SO_RCVTIMEO/SO_SNDTIMEO, SO_LINGER, SO_ERROR, MSG_DONTWAIT,
 *    MSG_NOSIGNAL, MSG_WAITALL) are translated here.  See
 *    <sys/socket.h>.  The timeouts are not just translated: CE
 *    ws2 does not implement SO_RCVTIMEO/SO_SNDTIMEO at all
 *    (QEMU-measured 2026-12-12: setsockopt with a DWORD
 *    millisecond value returns WSAENOPROTOOPT; the CE getsockopt
 *    documentation likewise lists both as unsupported), so they
 *    are stored per socket here and enforced with a ws2 select
 *    wait before the blocking recv/send/read/write/accept call.
 *    Expiry reports EAGAIN, as on Linux/BSD.
 *  - sockaddr_in/sockaddr_in6 are byte-identical to the device
 *    layout and pass through.  The device addrinfo layout is not
 *    (ai_canonname/ai_addr order), so getaddrinfo translates into
 *    its own allocation.
 *  - WSA error codes translate to errno (table below); send/write
 *    to a reset connection report EPIPE, as POSIX code expects.
 *  - getaddrinfo answers numeric nodes, "localhost" and NULL nodes
 *    locally, so loopback works with no DNS configured (QEMU);
 *    other names go to the device resolver.  getnameinfo falls back
 *    to numeric formatting when the device lookup fails.
 *  - No AF_UNIX (EAFNOSUPPORT); socketpair()/pipe() are synthesised
 *    over loopback TCP.  No ancillary data (sendmsg msg_control
 *    must be empty), no SIGPIPE, no signal interruption (EINTR
 *    never happens), select() does not update its timeout.
 *
 * QEMU-measured 2026-12-12 (socket-run artifact 11): WSAStartup,
 * socket() and gethostname work; setsockopt SO_RCVTIMEO returns
 * WSAENOPROTOOPT (see above), which gated off the rest of the
 * sample.  Still unmeasured: bind/listen/connect/accept loopback,
 * sockaddr filling by accept/getsockname, getaddrinfo behaviour
 * for real names, FIONBIO, other SO_* acceptance.  The socket-run
 * sample (wince-smoke/socket_run.cpp) measures exactly the
 * loopback path, with per-stage markers; see design/socket.md.
 *
 *===----------------------------------------------------------------------===*/

#include "libc_internal.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

/* --- WSAStartup once / WSACleanup at fini -------------------------- */

static volatile int32_t ws_state; /* 0=uninit 1=initing 2=ready 3=failed */
static int ws_init_error;         /* WSA code when ws_state == 3 */

static int errno_from_wsa(int wsa);

static int ensure_ws(void) {
  for (;;) {
    int32_t state = ws_state;
    if (state == 2)
      return 0;
    if (state == 3) {
      errno = errno_from_wsa(ws_init_error);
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
        errno = errno_from_wsa(rc);
        return -1;
      }
      return 0;
    }
    Sleep(1); /* another thread is initialising */
  }
}

void __wince_socket_fini(void) {
  if (ws_state == 2) {
    __wince_ws2_WSACleanup();
    InterlockedExchange(&ws_state, 0);
  }
}

/* --- WSA error -> errno -------------------------------------------- */

static int errno_from_wsa(int wsa) {
  switch (wsa) {
  case 0:
    return 0;
  case 10004: /* WSAEINTR */
    return EINTR;
  case 10009: /* WSAEBADF */
    return EBADF;
  case 10013: /* WSAEACCES */
    return EACCES;
  case 10014: /* WSAEFAULT */
    return EFAULT;
  case 10022: /* WSAEINVAL */
    return EINVAL;
  case 10024: /* WSAEMFILE */
    return EMFILE;
  case 10035: /* WSAEWOULDBLOCK */
    return EAGAIN;
  case 10036: /* WSAEINPROGRESS */
    return EINPROGRESS;
  case 10037: /* WSAEALREADY */
    return EALREADY;
  case 10038: /* WSAENOTSOCK */
    return ENOTSOCK;
  case 10039: /* WSAEDESTADDRREQ */
    return EDESTADDRREQ;
  case 10040: /* WSAEMSGSIZE */
    return EMSGSIZE;
  case 10041: /* WSAEPROTOTYPE */
    return EPROTOTYPE;
  case 10042: /* WSAENOPROTOOPT */
    return ENOPROTOOPT;
  case 10043: /* WSAEPROTONOSUPPORT */
  case 10044: /* WSAESOCKTNOSUPPORT */
    return EPROTONOSUPPORT;
  case 10045: /* WSAEOPNOTSUPP */
    return EOPNOTSUPP;
  case 10047: /* WSAEAFNOSUPPORT */
  case 10046: /* WSAEPFNOSUPPORT */
    return EAFNOSUPPORT;
  case 10048: /* WSAEADDRINUSE */
    return EADDRINUSE;
  case 10049: /* WSAEADDRNOTAVAIL */
    return EADDRNOTAVAIL;
  case 10050: /* WSAENETDOWN */
    return ENETDOWN;
  case 10051: /* WSAENETUNREACH */
    return ENETUNREACH;
  case 10052: /* WSAENETRESET */
    return ENETRESET;
  case 10053: /* WSAECONNABORTED */
    return ECONNABORTED;
  case 10054: /* WSAECONNRESET */
    return ECONNRESET;
  case 10055: /* WSAENOBUFS */
    return ENOBUFS;
  case 10056: /* WSAEISCONN */
    return EISCONN;
  case 10057: /* WSAENOTCONN */
    return ENOTCONN;
  case 10058: /* WSAESHUTDOWN */
    return ESHUTDOWN;
  case 10060: /* WSAETIMEDOUT */
    return ETIMEDOUT;
  case 10061: /* WSAECONNREFUSED */
    return ECONNREFUSED;
  case 10064: /* WSAEHOSTDOWN */
    return EHOSTDOWN;
  case 10065: /* WSAEHOSTUNREACH */
    return EHOSTUNREACH;
  case 10091: /* WSASYSNOTREADY */
  case 10092: /* WSAVERNOTSUPPORTED */
  case 10093: /* WSANOTINITIALISED */
    return EIO;
  case 11001: /* WSAHOST_NOT_FOUND */
  case 11004: /* WSANO_DATA */
    return ENXIO;
  case 11002: /* WSATRY_AGAIN */
    return EAGAIN;
  default:
    return EIO;
  }
}

static int fail_wsa(void) {
  errno = errno_from_wsa(__wince_ws2_WSAGetLastError());
  return -1;
}

/* Validate fd is a socket and fetch the SOCKET.  Does not start
 * Winsock: an existing socket implies it is already up. */
static int sock_of(int fd, WINCE_SOCKET *out) {
  return __wince_fd_socket(fd, out);
}

/* --- SO_RCVTIMEO/SO_SNDTIMEO, implemented locally -------------------
 * CE ws2 rejects both options with WSAENOPROTOOPT (measured, see
 * header comment), so the values live here, keyed by SOCKET (dup'd
 * fds share the SOCKET and therefore the timeouts, as POSIX
 * requires).  A blocking recv/send/read/write/accept first waits
 * in ws2 select for at most the stored timeout; expiry is EAGAIN.
 * Nonblocking sockets never wait.  Entries are dropped on close so
 * a recycled SOCKET value starts from the defaults. */
/* == fd table size (src/file.c MAX_FDS): every live socket can
 * hold timeout state; 16 bytes x 1024 = 16 KiB in socket.o only. */
#define SOCK_STATE_MAX 1024
struct sock_state {
  WINCE_SOCKET sock; /* WINCE_INVALID_SOCKET = free slot */
  uint32_t rcv_ms;   /* 0 = wait forever */
  uint32_t snd_ms;
  int nonblock;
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

/* Caller holds the lock.  NULL when the table is full (timeouts
 * then silently do not apply; the fd table bounds live sockets to
 * the same count, so this only happens if entries leak). */
static struct sock_state *sock_state_of(WINCE_SOCKET s, int create) {
  struct sock_state *free_slot = NULL;
  for (int i = 0; i < SOCK_STATE_MAX; ++i) {
    if (sock_states[i].sock == s)
      return &sock_states[i];
    if (sock_states[i].sock == WINCE_INVALID_SOCKET && free_slot == NULL)
      free_slot = &sock_states[i];
  }
  if (!create || free_slot == NULL)
    return NULL;
  free_slot->sock = s;
  free_slot->rcv_ms = 0;
  free_slot->snd_ms = 0;
  free_slot->nonblock = 0;
  return free_slot;
}

static void sock_state_forget(WINCE_SOCKET s) {
  sock_states_acquire();
  struct sock_state *st = sock_state_of(s, 0);
  if (st != NULL)
    st->sock = WINCE_INVALID_SOCKET;
  sock_states_release();
}

static void sock_state_set_nonblock(WINCE_SOCKET s, int nonblock) {
  sock_states_acquire();
  struct sock_state *st = sock_state_of(s, nonblock);
  if (st != NULL)
    st->nonblock = nonblock;
  sock_states_release();
}

/* Wait until s is readable (for_write == 0) or writable, bounded
 * by the stored timeout.  0 = proceed with the device call (also
 * when no timeout applies); -1 with errno set (EAGAIN on expiry). */
static int wait_sock_ready(WINCE_SOCKET s, int for_write) {
  sock_states_acquire();
  struct sock_state *st = sock_state_of(s, 0);
  uint32_t ms = st == NULL ? 0 : (for_write ? st->snd_ms : st->rcv_ms);
  int nonblock = st == NULL ? 0 : st->nonblock;
  sock_states_release();
  if (ms == 0 || nonblock)
    return 0;
  WINCE_FD_SET set;
  set.fd_count = 1;
  set.fd_array[0] = s;
  struct timeval tv;
  tv.tv_sec = (time_t)(ms / 1000);
  tv.tv_usec = (long)(ms % 1000) * 1000;
  int rc = __wince_ws2_select(0, for_write ? NULL : &set,
                              for_write ? &set : NULL, NULL, &tv);
  if (rc == WINCE_SOCKET_ERROR)
    return fail_wsa();
  if (rc == 0) {
    errno = EAGAIN; /* timeout expiry, Linux/BSD semantics */
    return -1;
  }
  return 0;
}

static int check_addr(const struct sockaddr *addr, socklen_t len) {
  if (addr == NULL) {
    errno = EFAULT;
    return -1;
  }
  if (len < sizeof(sa_family_t)) {
    errno = EINVAL;
    return -1;
  }
  switch (addr->sa_family) {
  case AF_INET:
    if (len < sizeof(struct sockaddr_in)) {
      errno = EINVAL;
      return -1;
    }
    return 0;
  case AF_INET6:
    if (len < sizeof(struct sockaddr_in6)) {
      errno = EINVAL;
      return -1;
    }
    return 0;
  default:
    errno = EAFNOSUPPORT;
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

/* Weak-hook target for fcntl(F_SETFL, O_NONBLOCK) in file.c. */
int __wince_socket_set_nonblock(WINCE_SOCKET sock, int nonblock) {
  return set_nonblock_sock(sock, nonblock);
}

/* Weak-hook target for ioctl(FIONREAD) in posix.c. */
int __wince_socket_fionread(WINCE_SOCKET sock, int *bytes_out) {
  unsigned long arg = 0;
  if (__wince_ws2_ioctlsocket(sock, (long)WINCE_FIONREAD, &arg) ==
      WINCE_SOCKET_ERROR)
    return fail_wsa();
  *bytes_out = (int)arg;
  return 0;
}

/* --- byte order (host is little-endian) ---------------------------- */

uint16_t htons(uint16_t v) { return __builtin_bswap16(v); }
uint16_t ntohs(uint16_t v) { return __builtin_bswap16(v); }
uint32_t htonl(uint32_t v) { return __builtin_bswap32(v); }
uint32_t ntohl(uint32_t v) { return __builtin_bswap32(v); }

const struct in6_addr in6addr_any = {{{0}}};
const struct in6_addr in6addr_loopback = {
    {{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}}};

/* --- address text conversion (no device export) -------------------- */

static int parse_ipv4_strict(const char *src, uint8_t out[4]) {
  const char *p = src;
  for (int i = 0; i < 4; ++i) {
    if (*p < '0' || *p > '9')
      return 0;
    unsigned val = 0;
    int digits = 0;
    while (*p >= '0' && *p <= '9') {
      val = val * 10 + (unsigned)(*p - '0');
      if (val > 255 || ++digits > 3)
        return 0;
      ++p;
    }
    out[i] = (uint8_t)val;
    if (i < 3) {
      if (*p != '.')
        return 0;
      ++p;
    }
  }
  return *p == '\0';
}

static int hex_digit(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

static int parse_ipv6(const char *src, uint8_t out[16]) {
  uint16_t groups[8];
  int ngroups = 0;
  int double_colon = -1; /* group index where "::" sits */
  const char *p = src;
  if (p[0] == ':' && p[1] == ':') {
    double_colon = 0;
    p += 2;
    if (*p == '\0') {
      memset(out, 0, 16);
      return 1;
    }
  } else if (*p == ':') {
    return 0;
  }
  while (*p != '\0') {
    if (ngroups >= 8)
      return 0;
    /* Embedded IPv4 tail counts as two groups. */
    const char *dot = strchr(p, '.');
    const char *colon = strchr(p, ':');
    if (dot != NULL && (colon == NULL || dot < colon)) {
      uint8_t v4[4];
      if (ngroups > 6 || !parse_ipv4_strict(p, v4))
        return 0;
      groups[ngroups++] = (uint16_t)((v4[0] << 8) | v4[1]);
      groups[ngroups++] = (uint16_t)((v4[2] << 8) | v4[3]);
      p += strlen(p);
      break;
    }
    unsigned val = 0;
    int digits = 0;
    while (hex_digit(*p) >= 0) {
      val = val * 16 + (unsigned)hex_digit(*p);
      if (val > 0xFFFF || ++digits > 4)
        return 0;
      ++p;
    }
    if (digits == 0)
      return 0;
    groups[ngroups++] = (uint16_t)val;
    if (*p == '\0')
      break;
    if (*p != ':')
      return 0;
    ++p;
    if (*p == ':') {
      if (double_colon >= 0)
        return 0;
      double_colon = ngroups;
      ++p;
      if (*p == '\0')
        break;
    } else if (*p == '\0') {
      return 0; /* trailing single ':' */
    }
  }
  if (double_colon < 0) {
    if (ngroups != 8)
      return 0;
  } else if (ngroups >= 8) {
    return 0; /* "::" must compress at least one group */
  }
  memset(out, 0, 16);
  int zeros = 8 - ngroups;
  for (int i = 0; i < ngroups; ++i) {
    int pos = (double_colon >= 0 && i >= double_colon) ? i + zeros : i;
    out[pos * 2] = (uint8_t)(groups[i] >> 8);
    out[pos * 2 + 1] = (uint8_t)groups[i];
  }
  return 1;
}

int inet_pton(int af, const char *src, void *dst) {
  if (src == NULL || dst == NULL) {
    errno = EFAULT;
    return -1;
  }
  if (af == AF_INET)
    return parse_ipv4_strict(src, (uint8_t *)dst) ? 1 : 0;
  if (af == AF_INET6)
    return parse_ipv6(src, (uint8_t *)dst) ? 1 : 0;
  errno = EAFNOSUPPORT;
  return -1;
}

/* Append `s` at *w, keeping room for the NUL; 0 when it fits. */
static int append_str(char **w, char *end, const char *s) {
  size_t len = strlen(s);
  if ((size_t)(end - *w) < len + 1)
    return -1;
  memcpy(*w, s, len);
  *w += len;
  **w = '\0';
  return 0;
}

static int append_uint(char **w, char *end, unsigned val, int hex) {
  char tmp[16];
  int n = 0;
  if (val == 0)
    tmp[n++] = '0';
  char rev[16];
  int r = 0;
  while (val != 0) {
    unsigned d = hex ? (val & 0xF) : (val % 10);
    rev[r++] = (char)(d < 10 ? '0' + (int)d : 'a' + (int)d - 10);
    val = hex ? (val >> 4) : (val / 10);
  }
  while (r > 0)
    tmp[n++] = rev[--r];
  tmp[n] = '\0';
  return append_str(w, end, tmp);
}

const char *inet_ntop(int af, const void *src, char *dst, size_t size) {
  if (src == NULL || dst == NULL || size == 0) {
    errno = EFAULT;
    return NULL;
  }
  char *w = dst;
  char *end = dst + size;
  *w = '\0';
  if (af == AF_INET) {
    const uint8_t *b = (const uint8_t *)src;
    for (int i = 0; i < 4; ++i) {
      if ((i > 0 && append_str(&w, end, ".") != 0) ||
          append_uint(&w, end, b[i], 0) != 0) {
        errno = ENOSPC;
        return NULL;
      }
    }
    return dst;
  }
  if (af != AF_INET6) {
    errno = EAFNOSUPPORT;
    return NULL;
  }
  const uint8_t *b = (const uint8_t *)src;
  uint16_t g[8];
  for (int i = 0; i < 8; ++i)
    g[i] = (uint16_t)((b[i * 2] << 8) | b[i * 2 + 1]);
  /* IPv4-mapped ::ffff:a.b.c.d prints in mixed form. */
  int mapped = g[0] == 0 && g[1] == 0 && g[2] == 0 && g[3] == 0 &&
               g[4] == 0 && g[5] == 0xFFFF;
  int best_start = -1, best_len = 0;
  for (int i = 0; i < 8;) {
    if (g[i] != 0) {
      ++i;
      continue;
    }
    int j = i;
    while (j < 8 && g[j] == 0)
      ++j;
    if (j - i > best_len) {
      best_len = j - i;
      best_start = i;
    }
    i = j;
  }
  if (best_len < 2)
    best_start = -1;
  int last_group = mapped ? 5 : 7;
  for (int i = 0; i <= last_group;) {
    if (i == best_start) {
      if (append_str(&w, end, "::") != 0) {
        errno = ENOSPC;
        return NULL;
      }
      i += best_len;
      if (i > last_group)
        break;
      continue;
    }
    if (w != dst && w[-1] != ':' && append_str(&w, end, ":") != 0) {
      errno = ENOSPC;
      return NULL;
    }
    if (append_uint(&w, end, g[i], 1) != 0) {
      errno = ENOSPC;
      return NULL;
    }
    ++i;
  }
  if (mapped) {
    char v4[INET_ADDRSTRLEN];
    if (inet_ntop(AF_INET, b + 12, v4, sizeof(v4)) == NULL ||
        append_str(&w, end, ":") != 0 || append_str(&w, end, v4) != 0) {
      errno = ENOSPC;
      return NULL;
    }
  }
  if (dst[0] == '\0') /* cannot happen, but never return empty */
    append_str(&w, end, "::");
  return dst;
}

/* Classic inet_aton grammar: 1-4 parts, decimal/octal/hex, the last
 * part spans the remaining bytes. */
int inet_aton(const char *cp, struct in_addr *addr) {
  if (cp == NULL)
    return 0;
  uint32_t parts[4];
  int nparts = 0;
  const char *p = cp;
  for (;;) {
    if (nparts >= 4 || *p == '\0')
      return 0;
    char *endp = NULL;
    unsigned long val = strtoul(p, &endp, 0);
    if (endp == p || val > 0xFFFFFFFFul)
      return 0;
    parts[nparts++] = (uint32_t)val;
    p = endp;
    if (*p == '\0')
      break;
    if (*p != '.')
      return 0;
    ++p;
  }
  for (int i = 0; i < nparts - 1; ++i)
    if (parts[i] > 255)
      return 0;
  uint32_t last = parts[nparts - 1];
  int last_bytes = 4 - (nparts - 1);
  if (last_bytes < 4 && last >= (1u << (8 * last_bytes)))
    return 0;
  uint32_t host = last;
  for (int i = 0; i < nparts - 1; ++i)
    host |= parts[i] << (8 * (3 - i));
  if (addr != NULL)
    addr->s_addr = htonl(host);
  return 1;
}

in_addr_t inet_addr(const char *cp) {
  struct in_addr addr;
  if (!inet_aton(cp, &addr))
    return INADDR_NONE;
  return addr.s_addr;
}

char *inet_ntoa(struct in_addr in) {
  static _Thread_local char buf[INET_ADDRSTRLEN];
  inet_ntop(AF_INET, &in, buf, sizeof(buf));
  return buf;
}

/* --- socket creation / connection ---------------------------------- */

int socket(int domain, int type, int protocol) {
  if (domain != AF_INET && domain != AF_INET6) {
    errno = EAFNOSUPPORT;
    return -1;
  }
  int nonblock = (type & SOCK_NONBLOCK) != 0;
  int base_type = type & ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
  if (base_type < SOCK_STREAM || base_type > SOCK_SEQPACKET) {
    errno = EPROTOTYPE;
    return -1;
  }
  if (ensure_ws() != 0)
    return -1;
  WINCE_SOCKET s = __wince_ws2_socket(domain, base_type, protocol);
  if (s == WINCE_INVALID_SOCKET)
    return fail_wsa();
  if (nonblock && set_nonblock_sock(s, 1) != 0) {
    int saved = errno;
    __wince_ws2_closesocket(s);
    errno = saved;
    return -1;
  }
  int fd = __wince_fd_alloc_socket(s, nonblock);
  if (fd < 0) {
    int saved = errno;
    __wince_ws2_closesocket(s);
    errno = saved;
    return -1;
  }
  return fd;
}

int bind(int fd, const struct sockaddr *addr, socklen_t len) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0 || check_addr(addr, len) != 0)
    return -1;
  if (__wince_ws2_bind(s, addr, (int)len) == WINCE_SOCKET_ERROR)
    return fail_wsa();
  return 0;
}

int listen(int fd, int backlog) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  if (backlog < 0)
    backlog = 0; /* SOMAXCONN-ish: device clamps */
  if (__wince_ws2_listen(s, backlog) == WINCE_SOCKET_ERROR)
    return fail_wsa();
  return 0;
}

int accept4(int fd, struct sockaddr *addr, socklen_t *len, int flags) {
  if (flags & ~(SOCK_NONBLOCK | SOCK_CLOEXEC)) {
    errno = EINVAL;
    return -1;
  }
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  /* SO_RCVTIMEO bounds accept() too (local enforcement, see
   * wait_sock_ready); a nonblocking listener skips the wait. */
  if (wait_sock_ready(s, 0) != 0)
    return -1;
  int addrlen = len != NULL ? (int)*len : 0;
  WINCE_SOCKET accepted =
      __wince_ws2_accept(s, addr, addr != NULL ? &addrlen : NULL);
  if (accepted == WINCE_INVALID_SOCKET)
    return fail_wsa();
  if (len != NULL && addr != NULL)
    *len = (socklen_t)addrlen;
  int nonblock = (flags & SOCK_NONBLOCK) != 0;
  if (set_nonblock_sock(accepted, nonblock) != 0) {
    int saved = errno;
    __wince_ws2_closesocket(accepted);
    errno = saved;
    return -1;
  }
  int newfd = __wince_fd_alloc_socket(accepted, nonblock);
  if (newfd < 0) {
    int saved = errno;
    __wince_ws2_closesocket(accepted);
    errno = saved;
    return -1;
  }
  return newfd;
}

int accept(int fd, struct sockaddr *addr, socklen_t *len) {
  return accept4(fd, addr, len, 0);
}

int connect(int fd, const struct sockaddr *addr, socklen_t len) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0 || check_addr(addr, len) != 0)
    return -1;
  if (__wince_ws2_connect(s, addr, (int)len) == WINCE_SOCKET_ERROR)
    return fail_wsa(); /* EINPROGRESS for nonblocking, as POSIX */
  return 0;
}

int shutdown(int fd, int how) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  if (how < SHUT_RD || how > SHUT_RDWR) {
    errno = EINVAL;
    return -1;
  }
  if (__wince_ws2_shutdown(s, how) == WINCE_SOCKET_ERROR)
    return fail_wsa();
  return 0;
}

int getsockname(int fd, struct sockaddr *addr, socklen_t *len) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  if (addr == NULL || len == NULL) {
    errno = EFAULT;
    return -1;
  }
  int addrlen = (int)*len;
  if (__wince_ws2_getsockname(s, addr, &addrlen) == WINCE_SOCKET_ERROR)
    return fail_wsa();
  *len = (socklen_t)addrlen;
  return 0;
}

int getpeername(int fd, struct sockaddr *addr, socklen_t *len) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  if (addr == NULL || len == NULL) {
    errno = EFAULT;
    return -1;
  }
  int addrlen = (int)*len;
  if (__wince_ws2_getpeername(s, addr, &addrlen) == WINCE_SOCKET_ERROR)
    return fail_wsa();
  *len = (socklen_t)addrlen;
  return 0;
}

/* --- socket options (with the translations POSIX requires) -------- */

int setsockopt(int fd, int level, int optname, const void *optval,
               socklen_t optlen) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  if (optval == NULL && optlen != 0) {
    errno = EFAULT;
    return -1;
  }
  if (level == SOL_SOCKET &&
      (optname == SO_RCVTIMEO || optname == SO_SNDTIMEO)) {
    if (optlen < sizeof(struct timeval)) {
      errno = EINVAL;
      return -1;
    }
    const struct timeval *tv = (const struct timeval *)optval;
    if (tv->tv_sec < 0 || tv->tv_usec < 0) {
      errno = EINVAL;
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
    if (st != NULL) {
      if (optname == SO_RCVTIMEO)
        st->rcv_ms = (uint32_t)ms;
      else
        st->snd_ms = (uint32_t)ms;
    }
    sock_states_release();
    return 0;
  }
  if (level == SOL_SOCKET && optname == SO_LINGER) {
    if (optlen < sizeof(struct linger)) {
      errno = EINVAL;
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

int getsockopt(int fd, int level, int optname, void *optval,
               socklen_t *optlen) {
  WINCE_SOCKET s;
  if (sock_of(fd, &s) != 0)
    return -1;
  if (optval == NULL || optlen == NULL) {
    errno = EFAULT;
    return -1;
  }
  if (level == SOL_SOCKET &&
      (optname == SO_RCVTIMEO || optname == SO_SNDTIMEO)) {
    if (*optlen < sizeof(struct timeval)) {
      errno = EINVAL;
      return -1;
    }
    /* Stored locally (CE ws2 does not implement the option);
     * never set means 0 = wait forever. */
    sock_states_acquire();
    struct sock_state *st = sock_state_of(s, 0);
    uint32_t ms = st == NULL ? 0
                             : (optname == SO_RCVTIMEO ? st->rcv_ms
                                                       : st->snd_ms);
    sock_states_release();
    struct timeval *tv = (struct timeval *)optval;
    tv->tv_sec = (time_t)(ms / 1000);
    tv->tv_usec = (long)(ms % 1000) * 1000;
    *optlen = sizeof(struct timeval);
    return 0;
  }
  if (level == SOL_SOCKET && optname == SO_LINGER) {
    if (*optlen < sizeof(struct linger)) {
      errno = EINVAL;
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
    /* Device reports a WSA code; POSIX callers expect an errno. */
    int *err = (int *)optval;
    *err = errno_from_wsa(*err);
  }
  *optlen = (socklen_t)len;
  return 0;
}

/* --- data transfer -------------------------------------------------- */

/* MSG_DONTWAIT has no device flag: toggle FIONBIO around the call
 * when the socket is currently blocking.  This is not atomic
 * against other threads using the same socket (documented). */
static int begin_dontwait(int fd, WINCE_SOCKET s, int flags, int *toggled) {
  *toggled = 0;
  if ((flags & MSG_DONTWAIT) == 0)
    return 0;
  if (__wince_fd_nonblock(fd) != 0)
    return 0; /* already nonblocking (or bad fd, handled earlier) */
  if (set_nonblock_sock(s, 1) != 0)
    return -1;
  *toggled = 1;
  return 0;
}

static void end_dontwait(WINCE_SOCKET s, int toggled) {
  if (toggled) {
    int saved = errno;
    set_nonblock_sock(s, 0);
    errno = saved;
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
  if (buf == NULL && len != 0) {
    errno = EFAULT;
    return -1;
  }
  if (use_addr && addr != NULL && check_addr(addr, addrlen) != 0)
    return -1;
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
                            addr != NULL ? (int)addrlen : 0);
  else
    rc = __wince_ws2_send(s, (const char *)buf, clamp_len(len),
                          device_flags(flags));
  int wsa = rc == WINCE_SOCKET_ERROR ? __wince_ws2_WSAGetLastError() : 0;
  end_dontwait(s, toggled);
  if (rc == WINCE_SOCKET_ERROR) {
    /* POSIX send/write to a dead peer is EPIPE, not ECONNRESET. */
    errno = (wsa == 10053 || wsa == 10054) ? EPIPE : errno_from_wsa(wsa);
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
  if (buf == NULL && len != 0) {
    errno = EFAULT;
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
    int addrlen_int = (use_addr && addr != NULL && addrlen != NULL)
                          ? (int)*addrlen
                          : 0;
    int rc;
    if (use_addr)
      rc = __wince_ws2_recvfrom(s, (char *)buf + done,
                                clamp_len(len - done), device_flags(flags),
                                addr,
                                addr != NULL ? &addrlen_int : NULL);
    else
      rc = __wince_ws2_recv(s, (char *)buf + done, clamp_len(len - done),
                            device_flags(flags));
    if (rc == WINCE_SOCKET_ERROR) {
      int wsa = __wince_ws2_WSAGetLastError();
      if (done > 0) {
        result = (ssize_t)done;
      } else {
        errno = errno_from_wsa(wsa);
        result = -1;
      }
      break;
    }
    if (use_addr && addr != NULL && addrlen != NULL)
      *addrlen = (socklen_t)addrlen_int;
    done += (size_t)rc;
    if (!waitall || rc == 0 || done >= len) {
      result = (ssize_t)done;
      break;
    }
  }
  end_dontwait(s, toggled);
  return result;
}

ssize_t send(int fd, const void *buf, size_t len, int flags) {
  return send_common(fd, buf, len, flags, NULL, 0, 0);
}

ssize_t sendto(int fd, const void *buf, size_t len, int flags,
               const struct sockaddr *addr, socklen_t addrlen) {
  return send_common(fd, buf, len, flags, addr, addrlen, 1);
}

ssize_t recv(int fd, void *buf, size_t len, int flags) {
  return recv_common(fd, buf, len, flags, NULL, NULL, 0);
}

ssize_t recvfrom(int fd, void *buf, size_t len, int flags,
                 struct sockaddr *addr, socklen_t *addrlen) {
  return recv_common(fd, buf, len, flags, addr, addrlen, 1);
}

/* Weak-hook targets for read/write/close in file.c. */
ssize_t __wince_socket_read(WINCE_SOCKET sock, void *buf, size_t count) {
  if (wait_sock_ready(sock, 0) != 0)
    return -1;
  int rc = __wince_ws2_recv(sock, (char *)buf, clamp_len(count), 0);
  if (rc == WINCE_SOCKET_ERROR)
    return fail_wsa();
  return rc;
}

ssize_t __wince_socket_write(WINCE_SOCKET sock, const void *buf,
                             size_t count) {
  if (wait_sock_ready(sock, 1) != 0)
    return -1;
  int rc = __wince_ws2_send(sock, (const char *)buf, clamp_len(count), 0);
  if (rc == WINCE_SOCKET_ERROR) {
    int wsa = __wince_ws2_WSAGetLastError();
    errno = (wsa == 10053 || wsa == 10054) ? EPIPE : errno_from_wsa(wsa);
    return -1;
  }
  return rc;
}

int __wince_socket_close(WINCE_SOCKET sock) {
  int rc = __wince_ws2_closesocket(sock);
  sock_state_forget(sock); /* SOCKET value may be recycled */
  if (rc == WINCE_SOCKET_ERROR)
    return fail_wsa();
  return 0;
}

/* sendmsg/recvmsg via a gather/scatter copy (no ancillary data). */
static ssize_t iov_total(const struct iovec *iov, int iovcnt) {
  if (iovcnt < 0 || iovcnt > 1024 || (iovcnt > 0 && iov == NULL)) {
    errno = EINVAL;
    return -1;
  }
  size_t total = 0;
  for (int i = 0; i < iovcnt; ++i) {
    if (iov[i].iov_base == NULL && iov[i].iov_len != 0) {
      errno = EFAULT;
      return -1;
    }
    total += iov[i].iov_len;
    if (total > 0x40000000u) {
      errno = EMSGSIZE;
      return -1;
    }
  }
  return (ssize_t)total;
}

ssize_t sendmsg(int fd, const struct msghdr *msg, int flags) {
  if (msg == NULL) {
    errno = EFAULT;
    return -1;
  }
  if (msg->msg_control != NULL && msg->msg_controllen != 0) {
    errno = EINVAL; /* no ancillary data on this layer */
    return -1;
  }
  ssize_t total = iov_total(msg->msg_iov, msg->msg_iovlen);
  if (total < 0)
    return -1;
  char *buf = (char *)malloc(total > 0 ? (size_t)total : 1);
  if (buf == NULL) {
    errno = ENOMEM;
    return -1;
  }
  size_t off = 0;
  for (int i = 0; i < msg->msg_iovlen; ++i) {
    memcpy(buf + off, msg->msg_iov[i].iov_base, msg->msg_iov[i].iov_len);
    off += msg->msg_iov[i].iov_len;
  }
  ssize_t rc = sendto(fd, buf, (size_t)total, flags,
                      (const struct sockaddr *)msg->msg_name,
                      msg->msg_namelen);
  free(buf);
  return rc;
}

ssize_t recvmsg(int fd, struct msghdr *msg, int flags) {
  if (msg == NULL) {
    errno = EFAULT;
    return -1;
  }
  if (msg->msg_control != NULL && msg->msg_controllen != 0) {
    errno = EINVAL;
    return -1;
  }
  ssize_t total = iov_total(msg->msg_iov, msg->msg_iovlen);
  if (total < 0)
    return -1;
  char *buf = (char *)malloc(total > 0 ? (size_t)total : 1);
  if (buf == NULL) {
    errno = ENOMEM;
    return -1;
  }
  socklen_t addrlen = msg->msg_namelen;
  ssize_t rc = recvfrom(fd, buf, (size_t)total, flags,
                        (struct sockaddr *)msg->msg_name,
                        msg->msg_name != NULL ? &addrlen : NULL);
  if (rc >= 0) {
    msg->msg_namelen = addrlen;
    msg->msg_flags = 0;
    size_t off = 0;
    size_t remaining = (size_t)rc;
    for (int i = 0; i < msg->msg_iovlen && remaining > 0; ++i) {
      size_t chunk = msg->msg_iov[i].iov_len < remaining
                         ? msg->msg_iov[i].iov_len
                         : remaining;
      memcpy(msg->msg_iov[i].iov_base, buf + off, chunk);
      off += chunk;
      remaining -= chunk;
    }
  }
  free(buf);
  return rc;
}

/* readv/writev are in src/file.c (over read/write, which dispatch
 * socket fds here), so file-only programs need not link socket.o. */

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

/* Mark every fd in `in` whose SOCKET is in the (ws2-compacted)
 * ready set `ws` into `out`; returns how many were newly marked. */
static int mark_ready_sockets(int nfds, const fd_set *in, fd_set *out,
                              const WINCE_FD_SET *ws) {
  if (out == NULL)
    return 0;
  int count = 0;
  for (unsigned i = 0; i < ws->fd_count; ++i) {
    /* Recover fds by matching the SOCKET value; every dup'd fd
     * naming a ready socket is ready. */
    for (int fd = 0; fd < nfds; ++fd) {
      WINCE_SOCKET s;
      if (!FD_ISSET(fd, in) || __wince_fd_kind(fd) != WINCE_FD_SOCKET ||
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

int select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds,
           struct timeval *timeout) {
  if (nfds < 0 || nfds > FD_SETSIZE) {
    errno = EINVAL;
    return -1;
  }
  fd_set in_read, in_write, in_except;
  FD_ZERO(&in_read);
  FD_ZERO(&in_write);
  FD_ZERO(&in_except);
  if (readfds != NULL)
    in_read = *readfds;
  if (writefds != NULL)
    in_write = *writefds;
  if (exceptfds != NULL)
    in_except = *exceptfds;
  const fd_set *in[3] = {&in_read, &in_write, &in_except};
  fd_set *out[3] = {readfds, writefds, exceptfds};

  int nonsocket_ready = 0;
  int socket_want[3] = {0, 0, 0};
  for (int fd = 0; fd < nfds; ++fd) {
    int want[3] = {FD_ISSET(fd, &in_read), FD_ISSET(fd, &in_write),
                   FD_ISSET(fd, &in_except)};
    if (!want[0] && !want[1] && !want[2])
      continue;
    int kind = __wince_fd_kind(fd);
    if (kind == WINCE_FD_FREE) {
      errno = EBADF;
      return -1;
    }
    if (kind != WINCE_FD_SOCKET) {
      nonsocket_ready = 1;
      continue;
    }
    for (int side = 0; side < 3; ++side)
      socket_want[side] += want[side] != 0;
  }
  int have_sockets = socket_want[0] + socket_want[1] + socket_want[2] > 0;
  if (have_sockets && ensure_ws() != 0)
    return -1;

  if (!have_sockets && !nonsocket_ready) {
    /* Pure sleep (nfds == 0 or empty sets). */
    if (timeout == NULL) {
      for (;;)
        Sleep(3600000);
    }
    int64_t ms = (int64_t)timeout->tv_sec * 1000 + timeout->tv_usec / 1000;
    if (ms > 0)
      Sleep((DWORD)(ms > 0xFFFFFFFE ? 0xFFFFFFFE : ms));
  }

  for (int side = 0; side < 3; ++side)
    if (out[side] != NULL)
      FD_ZERO(out[side]);
  int count = 0;
  /* Non-socket fds: ready in every requested direction except the
   * exception set. */
  for (int fd = 0; fd < nfds; ++fd) {
    int kind = __wince_fd_kind(fd);
    if (kind == WINCE_FD_SOCKET || kind == WINCE_FD_FREE)
      continue;
    if (FD_ISSET(fd, &in_read) && readfds != NULL) {
      FD_SET(fd, readfds);
      ++count;
    }
    if (FD_ISSET(fd, &in_write) && writefds != NULL) {
      FD_SET(fd, writefds);
      ++count;
    }
  }
  if (!have_sockets)
    return count;

  int fits_device = socket_want[0] <= WINCE_FD_SETSIZE &&
                    socket_want[1] <= WINCE_FD_SETSIZE &&
                    socket_want[2] <= WINCE_FD_SETSIZE;
  if (fits_device && !nonsocket_ready) {
    /* Fast path: one blocking ws2 select, as before. */
    WINCE_FD_SET ws[3];
    for (int side = 0; side < 3; ++side) {
      ws[side].fd_count = 0;
      for (int fd = 0; fd < nfds; ++fd) {
        WINCE_SOCKET s;
        if (!FD_ISSET(fd, in[side]) ||
            __wince_fd_kind(fd) != WINCE_FD_SOCKET || sock_of(fd, &s) != 0)
          continue;
        ws[side].fd_array[ws[side].fd_count++] = s;
      }
    }
    int rc = __wince_ws2_select(0, ws[0].fd_count ? &ws[0] : NULL,
                                ws[1].fd_count ? &ws[1] : NULL,
                                ws[2].fd_count ? &ws[2] : NULL, timeout);
    if (rc == WINCE_SOCKET_ERROR)
      return fail_wsa();
    for (int side = 0; side < 3; ++side)
      count += mark_ready_sockets(nfds, in[side], out[side], &ws[side]);
    return count;
  }

  /* Polling path: chunk each side into device-sized ws2 sets.
   * One pass when a non-socket fd is already ready (the call must
   * not block); otherwise repeat until ready or timeout.  A NULL
   * timeout waits forever, as POSIX requires. */
  int64_t budget_ms = -1;
  if (timeout != NULL)
    budget_ms = (int64_t)timeout->tv_sec * 1000 + timeout->tv_usec / 1000;
  DWORD start_tick = GetTickCount();
  for (;;) {
    for (int side = 0; side < 3; ++side) {
      int fd = 0;
      while (fd < nfds) {
        WINCE_FD_SET ws;
        ws.fd_count = 0;
        while (fd < nfds && ws.fd_count < WINCE_FD_SETSIZE) {
          WINCE_SOCKET s;
          if (FD_ISSET(fd, in[side]) &&
              __wince_fd_kind(fd) == WINCE_FD_SOCKET &&
              sock_of(fd, &s) == 0)
            ws.fd_array[ws.fd_count++] = s;
          ++fd;
        }
        if (ws.fd_count == 0)
          continue;
        struct timeval zero = {0, 0};
        WINCE_FD_SET *sets[3] = {NULL, NULL, NULL};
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

int pselect(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds,
            const struct timespec *timeout, const void *sigmask) {
  (void)sigmask; /* no signals to mask */
  if (timeout == NULL)
    return select(nfds, readfds, writefds, exceptfds, NULL);
  struct timeval tv;
  tv.tv_sec = timeout->tv_sec;
  tv.tv_usec = timeout->tv_nsec / 1000;
  return select(nfds, readfds, writefds, exceptfds, &tv);
}

int poll(struct pollfd *fds, nfds_t nfds, int timeout) {
  if (nfds > 0 && fds == NULL) {
    errno = EFAULT;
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
    if (__wince_fd_kind(fds[i].fd) == WINCE_FD_FREE ||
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
  struct timeval *tvp = NULL;
  if (have_nval || timeout == 0) {
    tv.tv_sec = 0;
    tv.tv_usec = 0;
    tvp = &tv;
  } else if (timeout > 0) {
    tv.tv_sec = timeout / 1000;
    tv.tv_usec = (timeout % 1000) * 1000;
    tvp = &tv;
  }
  int rc = select(maxfd + 1, &readfds, &writefds, &exceptfds, tvp);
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

int ppoll(struct pollfd *fds, nfds_t nfds, const struct timespec *timeout,
          const void *sigmask) {
  (void)sigmask;
  if (timeout == NULL)
    return poll(fds, nfds, -1);
  int64_t ms = (int64_t)timeout->tv_sec * 1000 +
               (timeout->tv_nsec + 999999) / 1000000;
  if (ms > INT_MAX)
    ms = INT_MAX;
  return poll(fds, nfds, (int)ms);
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
  if (service == NULL) {
    *port_out = 0;
    return 1;
  }
  if (*service >= '0' && *service <= '9') {
    char *endp = NULL;
    unsigned long val = strtoul(service, &endp, 10);
    if (endp == service || *endp != '\0' || val > 65535)
      return 0;
    *port_out = (uint16_t)val;
    return 1;
  }
  for (size_t i = 0; i < sizeof(services) / sizeof(services[0]); ++i)
    if (strcmp(service, services[i].name) == 0) {
      *port_out = services[i].port;
      return 1;
    }
  return 0;
}

static struct addrinfo *make_addrinfo(int flags, int family, int socktype,
                                      int protocol, const void *addr,
                                      socklen_t addrlen,
                                      const char *canonname) {
  struct addrinfo *ai = (struct addrinfo *)calloc(1, sizeof(*ai));
  if (ai == NULL)
    return NULL;
  ai->ai_flags = flags;
  ai->ai_family = family;
  ai->ai_socktype = socktype;
  ai->ai_protocol = protocol;
  ai->ai_addrlen = addrlen;
  if (addr != NULL && addrlen != 0) {
    ai->ai_addr = (struct sockaddr *)malloc(addrlen);
    if (ai->ai_addr == NULL) {
      free(ai);
      return NULL;
    }
    memcpy(ai->ai_addr, addr, addrlen);
  }
  if (canonname != NULL) {
    ai->ai_canonname = strdup(canonname);
    if (ai->ai_canonname == NULL) {
      free(ai->ai_addr);
      free(ai);
      return NULL;
    }
  }
  return ai;
}

void freeaddrinfo(struct addrinfo *res) {
  while (res != NULL) {
    struct addrinfo *next = res->ai_next;
    free(res->ai_addr);
    free(res->ai_canonname);
    free(res);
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
    if (ai == NULL)
      return -1;
    if (*tail != NULL)
      (*tail)->ai_next = ai;
    else
      *head = ai;
    *tail = ai;
  }
  return 0;
}

/* Local synthesis for numeric nodes, "localhost" and NULL nodes.
 * Returns 1 when *res was filled, 0 when this is not a local case
 * (caller should ask the device), or an EAI_* code (< 0). */
static int getaddrinfo_local(const char *node, const char *service,
                             int flags, int family, int socktype,
                             int protocol, struct addrinfo **res) {
  uint16_t port;
  if (!parse_service_port(service, &port))
    return 0; /* named service we do not know: ask the device */
  if (flags & AI_NUMERICSERV) {
    if (service != NULL && !(*service >= '0' && *service <= '9'))
      return EAI_SERVICE;
  }
  struct addrinfo *head = NULL, *tail = NULL;
  const char *canonname = NULL;
  int want_v4 = family == AF_UNSPEC || family == AF_INET;
  int want_v6 = family == AF_UNSPEC || family == AF_INET6;

  if (node == NULL) {
    /* AI_PASSIVE: wildcard; otherwise loopback (POSIX). */
    if (want_v4) {
      struct sockaddr_in sin;
      memset(&sin, 0, sizeof(sin));
      sin.sin_family = AF_INET;
      sin.sin_port = htons(port);
      sin.sin_addr.s_addr =
          (flags & AI_PASSIVE) ? INADDR_ANY : htonl(INADDR_LOOPBACK);
      if (append_socktypes(&head, &tail, flags, AF_INET, socktype, protocol,
                           &sin, sizeof(sin), NULL) != 0)
        goto oom;
    }
    if (want_v6) {
      struct sockaddr_in6 sin6;
      memset(&sin6, 0, sizeof(sin6));
      sin6.sin6_family = AF_INET6;
      sin6.sin6_port = htons(port);
      if (!(flags & AI_PASSIVE))
        sin6.sin6_addr = in6addr_loopback;
      if (append_socktypes(&head, &tail, flags, AF_INET6, socktype,
                           protocol, &sin6, sizeof(sin6), NULL) != 0)
        goto oom;
    }
  } else {
    uint8_t v4[4], v6[16];
    int is_v4 = parse_ipv4_strict(node, v4);
    int is_v6 = !is_v4 && parse_ipv6(node, v6);
    int is_localhost = strcmp(node, "localhost") == 0;
    if (!is_v4 && !is_v6 && !is_localhost)
      return 0; /* real name: ask the device */
    if (is_localhost && (flags & AI_CANONNAME))
      canonname = "localhost";
    if (is_v4 || (is_localhost && want_v4)) {
      if (!want_v4)
        return EAI_FAMILY;
      struct sockaddr_in sin;
      memset(&sin, 0, sizeof(sin));
      sin.sin_family = AF_INET;
      sin.sin_port = htons(port);
      if (is_v4)
        memcpy(&sin.sin_addr, v4, 4);
      else
        sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      if (append_socktypes(&head, &tail, flags, AF_INET, socktype, protocol,
                           &sin, sizeof(sin), canonname) != 0)
        goto oom;
    }
    if (is_v6 || (is_localhost && want_v6 && family == AF_INET6)) {
      if (!want_v6)
        return EAI_FAMILY;
      struct sockaddr_in6 sin6;
      memset(&sin6, 0, sizeof(sin6));
      sin6.sin6_family = AF_INET6;
      sin6.sin6_port = htons(port);
      if (is_v6)
        memcpy(&sin6.sin6_addr, v6, 16);
      else
        sin6.sin6_addr = in6addr_loopback;
      if (append_socktypes(&head, &tail, flags, AF_INET6, socktype,
                           protocol, &sin6, sizeof(sin6), canonname) != 0)
        goto oom;
    }
    /* localhost + AF_UNSPEC deliberately yields IPv4 only: loopback
     * IPv6 availability on the device is unmeasured, and callers
     * that ask for AF_INET6 explicitly still get ::1. */
  }
  if (head == NULL)
    return EAI_SOCKTYPE;
  *res = head;
  return 1;
oom:
  freeaddrinfo(head);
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

int getaddrinfo(const char *node, const char *service,
                const struct addrinfo *hints, struct addrinfo **res) {
  if (res == NULL)
    return EAI_BADFLAGS;
  *res = NULL;
  if (node == NULL && service == NULL)
    return EAI_NONAME;
  int flags = 0, family = AF_UNSPEC, socktype = 0, protocol = 0;
  if (hints != NULL) {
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
  memset(&dev_hints, 0, sizeof(dev_hints));
  dev_hints.ai_flags = flags;
  dev_hints.ai_family = family;
  dev_hints.ai_socktype = socktype;
  dev_hints.ai_protocol = protocol;
  WINCE_ADDRINFO *dev_res = NULL;
  int rc = __wince_ws2_getaddrinfo(node, service, &dev_hints, &dev_res);
  if (rc != 0) {
    errno = errno_from_wsa(rc);
    return eai_from_wsa(rc);
  }
  /* Translate the device list into our layout (see header comment). */
  struct addrinfo *head = NULL, *tail = NULL;
  for (WINCE_ADDRINFO *dev = dev_res; dev != NULL; dev = dev->ai_next) {
    struct addrinfo *ai = make_addrinfo(
        dev->ai_flags, dev->ai_family, dev->ai_socktype, dev->ai_protocol,
        dev->ai_addr, (socklen_t)dev->ai_addrlen,
        (flags & AI_CANONNAME) ? dev->ai_canonname : NULL);
    if (ai == NULL) {
      freeaddrinfo(head);
      __wince_ws2_freeaddrinfo(dev_res);
      return EAI_MEMORY;
    }
    if (tail != NULL)
      tail->ai_next = ai;
    else
      head = ai;
    tail = ai;
  }
  __wince_ws2_freeaddrinfo(dev_res);
  if (head == NULL)
    return EAI_NONAME;
  *res = head;
  return 0;
}

const char *gai_strerror(int errcode) {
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

int getnameinfo(const struct sockaddr *addr, socklen_t addrlen, char *host,
                socklen_t hostlen, char *serv, socklen_t servlen,
                int flags) {
  if (addr == NULL || addrlen < sizeof(sa_family_t))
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
  if (host != NULL && hostlen > 0) {
    char text[INET6_ADDRSTRLEN];
    const void *src = addr->sa_family == AF_INET
                          ? (const void *)&((const struct sockaddr_in *)addr)
                                ->sin_addr
                          : (const void *)&((const struct sockaddr_in6 *)addr)
                                ->sin6_addr;
    if (inet_ntop(addr->sa_family, src, text, sizeof(text)) == NULL)
      return EAI_FAMILY;
    if (strlen(text) + 1 > hostlen)
      return EAI_OVERFLOW;
    strcpy(host, text);
  }
  if (serv != NULL && servlen > 0) {
    uint16_t port = addr->sa_family == AF_INET
                        ? ntohs(((const struct sockaddr_in *)addr)->sin_port)
                        : ntohs(((const struct sockaddr_in6 *)addr)->sin6_port);
    char text[8];
    char *w = text;
    append_uint(&w, text + sizeof(text), port, 0);
    if (strlen(text) + 1 > servlen)
      return EAI_OVERFLOW;
    strcpy(serv, text);
  }
  return 0;
}

int gethostname(char *name, size_t len) {
  if (name == NULL || len == 0) {
    errno = EFAULT;
    return -1;
  }
  if (ensure_ws() != 0)
    return -1;
  if (__wince_ws2_gethostname(name, (int)len) == WINCE_SOCKET_ERROR)
    return fail_wsa();
  name[len - 1] = '\0'; /* guarantee termination */
  return 0;
}

/* Legacy hostent/servent over getaddrinfo + the service table. */
int h_errno;

static _Thread_local struct hostent hostent_storage;
static _Thread_local char hostent_name[256];
static _Thread_local char *hostent_aliases[1];
static _Thread_local char *hostent_addr_list[2];
static _Thread_local struct in_addr hostent_addr;

struct hostent *gethostbyname(const char *name) {
  if (name == NULL) {
    h_errno = HOST_NOT_FOUND;
    return NULL;
  }
  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo *res = NULL;
  int rc = getaddrinfo(name, NULL, &hints, &res);
  if (rc != 0 || res == NULL) {
    h_errno = rc == EAI_AGAIN ? TRY_AGAIN : HOST_NOT_FOUND;
    return NULL;
  }
  hostent_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
  freeaddrinfo(res);
  size_t name_len = strlen(name);
  if (name_len >= sizeof(hostent_name))
    name_len = sizeof(hostent_name) - 1;
  memcpy(hostent_name, name, name_len);
  hostent_name[name_len] = '\0';
  hostent_aliases[0] = NULL;
  hostent_addr_list[0] = (char *)&hostent_addr;
  hostent_addr_list[1] = NULL;
  hostent_storage.h_name = hostent_name;
  hostent_storage.h_aliases = hostent_aliases;
  hostent_storage.h_addrtype = AF_INET;
  hostent_storage.h_length = 4;
  hostent_storage.h_addr_list = hostent_addr_list;
  return &hostent_storage;
}

struct hostent *gethostbyaddr(const void *addr, socklen_t len, int type) {
  if (addr == NULL || type != AF_INET || len < 4) {
    h_errno = NO_DATA;
    return NULL;
  }
  memcpy(&hostent_addr, addr, 4);
  inet_ntop(AF_INET, addr, hostent_name, sizeof(hostent_name));
  hostent_aliases[0] = NULL;
  hostent_addr_list[0] = (char *)&hostent_addr;
  hostent_addr_list[1] = NULL;
  hostent_storage.h_name = hostent_name;
  hostent_storage.h_aliases = hostent_aliases;
  hostent_storage.h_addrtype = AF_INET;
  hostent_storage.h_length = 4;
  hostent_storage.h_addr_list = hostent_addr_list;
  return &hostent_storage;
}

const char *hstrerror(int err) {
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

static _Thread_local struct servent servent_storage;
static _Thread_local char servent_name[64];
static _Thread_local char servent_proto[8];
static _Thread_local char *servent_aliases[1];

static struct servent *fill_servent(const char *name, uint16_t port,
                                    const char *proto) {
  size_t name_len = strlen(name);
  if (name_len >= sizeof(servent_name))
    name_len = sizeof(servent_name) - 1;
  memcpy(servent_name, name, name_len);
  servent_name[name_len] = '\0';
  const char *p = proto != NULL ? proto : "tcp";
  size_t proto_len = strlen(p);
  if (proto_len >= sizeof(servent_proto))
    proto_len = sizeof(servent_proto) - 1;
  memcpy(servent_proto, p, proto_len);
  servent_proto[proto_len] = '\0';
  servent_aliases[0] = NULL;
  servent_storage.s_name = servent_name;
  servent_storage.s_aliases = servent_aliases;
  servent_storage.s_port = htons(port);
  servent_storage.s_proto = servent_proto;
  return &servent_storage;
}

struct servent *getservbyname(const char *name, const char *proto) {
  if (name == NULL)
    return NULL;
  for (size_t i = 0; i < sizeof(services) / sizeof(services[0]); ++i)
    if (strcmp(name, services[i].name) == 0 &&
        (proto == NULL || strcmp(proto, services[i].proto) == 0))
      return fill_servent(services[i].name, services[i].port,
                          services[i].proto);
  uint16_t port;
  if (parse_service_port(name, &port) && *name >= '0' && *name <= '9')
    return fill_servent(name, port, proto);
  return NULL;
}

struct servent *getservbyport(int port, const char *proto) {
  uint16_t host_port = ntohs((uint16_t)port);
  for (size_t i = 0; i < sizeof(services) / sizeof(services[0]); ++i)
    if (services[i].port == host_port &&
        (proto == NULL || strcmp(proto, services[i].proto) == 0))
      return fill_servent(services[i].name, services[i].port,
                          services[i].proto);
  return NULL;
}

/* --- socketpair / pipe over loopback TCP ----------------------------- */

int socketpair(int domain, int type, int protocol, int sv[2]) {
  (void)protocol;
  if (sv == NULL) {
    errno = EFAULT;
    return -1;
  }
  if (domain != AF_INET && domain != AF_UNSPEC && domain != AF_UNIX) {
    errno = EAFNOSUPPORT;
    return -1;
  }
  int nonblock = (type & SOCK_NONBLOCK) != 0;
  int base_type = type & ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
  if (base_type != SOCK_STREAM) {
    errno = EOPNOTSUPP; /* only stream pairs are synthesised */
    return -1;
  }
  /* AF_UNIX is accepted as an alias: the pair is loopback TCP, so
   * getsockname() shows an inet address, not a path. */
  int listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (listener < 0)
    return -1;
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = 0;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  int client = -1, accepted = -1;
  if (bind(listener, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
      listen(listener, 1) != 0)
    goto fail;
  socklen_t addrlen = sizeof(addr);
  if (getsockname(listener, (struct sockaddr *)&addr, &addrlen) != 0)
    goto fail;
  client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (client < 0)
    goto fail;
  if (connect(client, (struct sockaddr *)&addr, sizeof(addr)) != 0)
    goto fail;
  accepted = accept(listener, NULL, NULL);
  if (accepted < 0)
    goto fail;
  close(listener);
  if (nonblock) {
    fcntl(client, F_SETFL, O_NONBLOCK);
    fcntl(accepted, F_SETFL, O_NONBLOCK);
  }
  sv[0] = client;
  sv[1] = accepted;
  return 0;
fail: {
    int saved = errno;
    if (accepted >= 0)
      close(accepted);
    if (client >= 0)
      close(client);
    close(listener);
    errno = saved;
    return -1;
  }
}

int pipe(int pipefd[2]) {
  /* A loopback socketpair: both ends are bidirectional and there is
   * no SIGPIPE, but the usual wakeup-pipe pattern works, and EOF
   * arrives when the other end closes. */
  return socketpair(AF_INET, SOCK_STREAM, 0, pipefd);
}

int _pipe(int pipefd[2], unsigned int psize, int mode) {
  (void)psize; /* loopback socketpair buffer size is not tunable */
  (void)mode;  /* everything is binary */
  return pipe(pipefd);
}
