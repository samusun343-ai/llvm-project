/* Host-only ws2 shim for host_socket_test.c (NOT built for WinCE).
 * Implements the __wince_ws2_* entry points src/socket.c calls, on
 * top of host sockets, emulating the Winsock contract socket.c
 * depends on: AF_INET6 == 23, SOL_SOCKET == 0xFFFF with Winsock
 * SO_* values, SO_RCVTIMEO as DWORD milliseconds, SO_ERROR as a
 * WSA code, Winsock fd_set layout, device addrinfo layout
 * (ai_canonname before ai_addr), WSA error codes from
 * WSAGetLastError.  Device/QEMU behaviour (whether ws2 loopback
 * works unconfigured, sockaddr filling, FIONBIO) is separate --
 * that is socket_run.cpp's job. */

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "../../crt/wince_api.h"

static _Thread_local int wsa_last_error;

static int wsa_from_errno(int e) {
  switch (e) {
  case EINTR: return 10004;
  case EBADF: return 10009;
  case EACCES: case EPERM: return 10013;
  case EFAULT: return 10014;
  case EINVAL: return 10022;
  case EMFILE: return 10024;
  case EAGAIN: return 10035;
  case EINPROGRESS: return 10036;
  case EALREADY: return 10037;
  case ENOTSOCK: return 10038;
  case EDESTADDRREQ: return 10039;
  case EMSGSIZE: return 10040;
  case EPROTOTYPE: return 10041;
  case ENOPROTOOPT: return 10042;
  case EPROTONOSUPPORT: return 10043;
  case EOPNOTSUPP: return 10045;
  case EAFNOSUPPORT: return 10047;
  case EADDRINUSE: return 10048;
  case EADDRNOTAVAIL: return 10049;
  case ENETDOWN: return 10050;
  case ENETUNREACH: return 10051;
  case ECONNABORTED: return 10053;
  case ECONNRESET: return 10054;
  case ENOBUFS: return 10055;
  case EISCONN: return 10056;
  case ENOTCONN: return 10057;
  case ETIMEDOUT: return 10060;
  case ECONNREFUSED: return 10061;
  case EHOSTUNREACH: return 10065;
  case EPIPE: return 10054;
  default: return 10022;
  }
}

static int fail(void) {
  wsa_last_error = wsa_from_errno(errno);
  return WINCE_SOCKET_ERROR;
}

/* Family translation: device AF_INET6 is 23, host is AF_INET6. */
static int family_to_host(int family) {
  return family == 23 ? AF_INET6 : family;
}
static int family_from_host(int family) {
  return family == AF_INET6 ? 23 : family;
}

/* Copy a sockaddr into host form (only the family value differs;
 * sockaddr_in/sockaddr_in6 field offsets match). */
static void addr_to_host(const void *in, int len,
                         struct sockaddr_storage *out) {
  memset(out, 0, sizeof(*out));
  if (in != NULL && len > 0)
    memcpy(out, in, (size_t)len < sizeof(*out) ? (size_t)len : sizeof(*out));
  out->ss_family = (sa_family_t)family_to_host(out->ss_family);
}
static void addr_from_host(void *out, int *len,
                           const struct sockaddr_storage *in) {
  if (out == NULL || len == NULL)
    return;
  struct sockaddr_storage tmp = *in;
  tmp.ss_family = (sa_family_t)family_from_host(tmp.ss_family);
  int copy = *len < (int)sizeof(tmp) ? *len : (int)sizeof(tmp);
  if (copy > 0)
    memcpy(out, &tmp, (size_t)copy);
  /* *len already holds the host-reported length. */
}

int __wince_ws2_WSAStartup(WORD version, WINCE_WSADATA *data) {
  (void)version;
  (void)data;
  return 0;
}
int __wince_ws2_WSACleanup(void) { return 0; }
int __wince_ws2_WSAGetLastError(void) { return wsa_last_error; }

WINCE_SOCKET __wince_ws2_socket(int af, int type, int protocol) {
  int fd = socket(family_to_host(af), type, protocol);
  if (fd < 0) {
    fail();
    return WINCE_INVALID_SOCKET;
  }
  return (WINCE_SOCKET)fd;
}
int __wince_ws2_closesocket(WINCE_SOCKET s) {
  return close((int)s) == 0 ? 0 : fail();
}
int __wince_ws2_bind(WINCE_SOCKET s, const void *addr, int addrlen) {
  struct sockaddr_storage host;
  addr_to_host(addr, addrlen, &host);
  return bind((int)s, (struct sockaddr *)&host, (socklen_t)addrlen) == 0
             ? 0
             : fail();
}
int __wince_ws2_listen(WINCE_SOCKET s, int backlog) {
  return listen((int)s, backlog) == 0 ? 0 : fail();
}
WINCE_SOCKET __wince_ws2_accept(WINCE_SOCKET s, void *addr, int *addrlen) {
  struct sockaddr_storage host;
  socklen_t hostlen = sizeof(host);
  int fd = accept((int)s, addr != NULL ? (struct sockaddr *)&host : NULL,
                  addr != NULL ? &hostlen : NULL);
  if (fd < 0) {
    fail();
    return WINCE_INVALID_SOCKET;
  }
  if (addr != NULL && addrlen != NULL) {
    int len = *addrlen;
    addr_from_host(addr, &len, &host);
    *addrlen = (int)hostlen;
  }
  return (WINCE_SOCKET)fd;
}
int __wince_ws2_connect(WINCE_SOCKET s, const void *addr, int addrlen) {
  struct sockaddr_storage host;
  addr_to_host(addr, addrlen, &host);
  return connect((int)s, (struct sockaddr *)&host, (socklen_t)addrlen) == 0
             ? 0
             : fail();
}
int __wince_ws2_send(WINCE_SOCKET s, const char *buf, int len, int flags) {
  ssize_t rc = send((int)s, buf, (size_t)len, flags);
  return rc < 0 ? fail() : (int)rc;
}
int __wince_ws2_recv(WINCE_SOCKET s, char *buf, int len, int flags) {
  ssize_t rc = recv((int)s, buf, (size_t)len, flags);
  return rc < 0 ? fail() : (int)rc;
}
int __wince_ws2_sendto(WINCE_SOCKET s, const char *buf, int len, int flags,
                       const void *addr, int addrlen) {
  struct sockaddr_storage host;
  addr_to_host(addr, addrlen, &host);
  ssize_t rc = sendto((int)s, buf, (size_t)len, flags,
                      addr != NULL ? (struct sockaddr *)&host : NULL,
                      (socklen_t)addrlen);
  return rc < 0 ? fail() : (int)rc;
}
int __wince_ws2_recvfrom(WINCE_SOCKET s, char *buf, int len, int flags,
                         void *addr, int *addrlen) {
  struct sockaddr_storage host;
  socklen_t hostlen = sizeof(host);
  ssize_t rc = recvfrom((int)s, buf, (size_t)len, flags,
                        addr != NULL ? (struct sockaddr *)&host : NULL,
                        addr != NULL ? &hostlen : NULL);
  if (rc < 0)
    return fail();
  if (addr != NULL && addrlen != NULL) {
    int l = *addrlen;
    addr_from_host(addr, &l, &host);
    *addrlen = (int)hostlen;
  }
  return (int)rc;
}
int __wince_ws2_shutdown(WINCE_SOCKET s, int how) {
  return shutdown((int)s, how) == 0 ? 0 : fail();
}
int __wince_ws2_getsockname(WINCE_SOCKET s, void *addr, int *addrlen) {
  struct sockaddr_storage host;
  socklen_t hostlen = sizeof(host);
  if (getsockname((int)s, (struct sockaddr *)&host, &hostlen) != 0)
    return fail();
  int len = *addrlen;
  addr_from_host(addr, &len, &host);
  *addrlen = (int)hostlen;
  return 0;
}
int __wince_ws2_getpeername(WINCE_SOCKET s, void *addr, int *addrlen) {
  struct sockaddr_storage host;
  socklen_t hostlen = sizeof(host);
  if (getpeername((int)s, (struct sockaddr *)&host, &hostlen) != 0)
    return fail();
  int len = *addrlen;
  addr_from_host(addr, &len, &host);
  *addrlen = (int)hostlen;
  return 0;
}

/* Winsock SO_* -> host SO_* (SOL_SOCKET 0xFFFF -> host SOL_SOCKET). */
static int optname_to_host(int level, int optname, int *host_level) {
  *host_level = level;
  if (level != 0xFFFF)
    return optname;
  *host_level = SOL_SOCKET;
  switch (optname) {
  case 0x0001: return SO_DEBUG;
  case 0x0002: return SO_ACCEPTCONN;
  case 0x0004: return SO_REUSEADDR;
  case 0x0008: return SO_KEEPALIVE;
  case 0x0010: return SO_DONTROUTE;
  case 0x0020: return SO_BROADCAST;
  case 0x0080: return SO_LINGER;
  case 0x0100: return SO_OOBINLINE;
  case 0x1001: return SO_SNDBUF;
  case 0x1002: return SO_RCVBUF;
  case 0x1005: return SO_SNDTIMEO;
  case 0x1006: return SO_RCVTIMEO;
  case 0x1007: return SO_ERROR;
  case 0x1008: return SO_TYPE;
  default: return optname;
  }
}

int __wince_ws2_setsockopt(WINCE_SOCKET s, int level, int optname,
                           const char *optval, int optlen) {
  int host_level;
  int host_opt = optname_to_host(level, optname, &host_level);
  if (level == 0xFFFF && (optname == 0x1005 || optname == 0x1006)) {
    uint32_t ms;
    memcpy(&ms, optval, sizeof(ms));
    struct timeval tv = {(time_t)(ms / 1000), (long)(ms % 1000) * 1000};
    return setsockopt((int)s, host_level, host_opt, &tv, sizeof(tv)) == 0
               ? 0
               : fail();
  }
  if (level == 0xFFFF && optname == 0x0080) {
    struct {
      uint16_t onoff, linger;
    } dev;
    memcpy(&dev, optval, sizeof(dev));
    struct linger ling = {dev.onoff, dev.linger};
    return setsockopt((int)s, host_level, host_opt, &ling, sizeof(ling)) == 0
               ? 0
               : fail();
  }
  return setsockopt((int)s, host_level, host_opt, optval,
                    (socklen_t)optlen) == 0
             ? 0
             : fail();
}

int __wince_ws2_getsockopt(WINCE_SOCKET s, int level, int optname,
                           char *optval, int *optlen) {
  int host_level;
  int host_opt = optname_to_host(level, optname, &host_level);
  if (level == 0xFFFF && (optname == 0x1005 || optname == 0x1006)) {
    struct timeval tv;
    socklen_t len = sizeof(tv);
    if (getsockopt((int)s, host_level, host_opt, &tv, &len) != 0)
      return fail();
    uint32_t ms = (uint32_t)(tv.tv_sec * 1000 + tv.tv_usec / 1000);
    memcpy(optval, &ms, sizeof(ms));
    *optlen = (int)sizeof(ms);
    return 0;
  }
  if (level == 0xFFFF && optname == 0x0080) {
    struct linger ling;
    socklen_t len = sizeof(ling);
    if (getsockopt((int)s, host_level, host_opt, &ling, &len) != 0)
      return fail();
    struct {
      uint16_t onoff, linger;
    } dev = {(uint16_t)ling.l_onoff, (uint16_t)ling.l_linger};
    memcpy(optval, &dev, sizeof(dev));
    *optlen = (int)sizeof(dev);
    return 0;
  }
  socklen_t len = (socklen_t)*optlen;
  if (getsockopt((int)s, host_level, host_opt, optval, &len) != 0)
    return fail();
  if (level == 0xFFFF && optname == 0x1007 && len >= sizeof(int)) {
    int err;
    memcpy(&err, optval, sizeof(err));
    err = err == 0 ? 0 : wsa_from_errno(err);
    memcpy(optval, &err, sizeof(err));
  }
  *optlen = (int)len;
  return 0;
}

int __wince_ws2_select(int nfds, WINCE_FD_SET *readfds, WINCE_FD_SET *writefds,
                       WINCE_FD_SET *exceptfds, const void *timeout) {
  (void)nfds;
  fd_set host_read, host_write, host_except;
  FD_ZERO(&host_read);
  FD_ZERO(&host_write);
  FD_ZERO(&host_except);
  int maxfd = -1;
  struct {
    WINCE_FD_SET *in;
    fd_set *out;
  } sides[3] = {{readfds, &host_read},
                {writefds, &host_write},
                {exceptfds, &host_except}};
  for (int side = 0; side < 3; ++side) {
    if (sides[side].in == NULL)
      continue;
    for (unsigned i = 0; i < sides[side].in->fd_count; ++i) {
      int fd = (int)sides[side].in->fd_array[i];
      FD_SET(fd, sides[side].out);
      if (fd > maxfd)
        maxfd = fd;
    }
  }
  struct timeval tv;
  struct timeval *tvp = NULL;
  if (timeout != NULL) {
    tv = *(const struct timeval *)timeout;
    tvp = &tv;
  }
  int rc = select(maxfd + 1, readfds ? &host_read : NULL,
                  writefds ? &host_write : NULL,
                  exceptfds ? &host_except : NULL, tvp);
  if (rc < 0)
    return fail();
  for (int side = 0; side < 3; ++side) {
    if (sides[side].in == NULL)
      continue;
    unsigned count = 0;
    for (unsigned i = 0; i < sides[side].in->fd_count; ++i) {
      int fd = (int)sides[side].in->fd_array[i];
      if (FD_ISSET(fd, sides[side].out))
        sides[side].in->fd_array[count++] = (WINCE_SOCKET)fd;
    }
    sides[side].in->fd_count = count;
  }
  return rc;
}

int __wince_ws2_ioctlsocket(WINCE_SOCKET s, long cmd, unsigned long *argp) {
  if (cmd == (long)WINCE_FIONBIO) {
    int flags = fcntl((int)s, F_GETFL);
    if (flags < 0)
      return fail();
    flags = *argp ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
    return fcntl((int)s, F_SETFL, flags) == 0 ? 0 : fail();
  }
  wsa_last_error = 10022;
  return WINCE_SOCKET_ERROR;
}

int __wince_ws2_getaddrinfo(const char *node, const char *service,
                            const WINCE_ADDRINFO *hints,
                            WINCE_ADDRINFO **res) {
  struct addrinfo host_hints;
  memset(&host_hints, 0, sizeof(host_hints));
  if (hints != NULL) {
    host_hints.ai_flags = hints->ai_flags;
    host_hints.ai_family = family_to_host(hints->ai_family);
    host_hints.ai_socktype = hints->ai_socktype;
    host_hints.ai_protocol = hints->ai_protocol;
  }
  struct addrinfo *host_res = NULL;
  int rc = getaddrinfo(node, service, hints ? &host_hints : NULL, &host_res);
  if (rc != 0) {
    wsa_last_error = rc == EAI_AGAIN ? 11002 : 11001;
    return wsa_last_error;
  }
  WINCE_ADDRINFO *head = NULL, **tail = &head;
  for (struct addrinfo *h = host_res; h != NULL; h = h->ai_next) {
    WINCE_ADDRINFO *dev = (WINCE_ADDRINFO *)calloc(1, sizeof(*dev));
    dev->ai_flags = h->ai_flags;
    dev->ai_family = family_from_host(h->ai_family);
    dev->ai_socktype = h->ai_socktype;
    dev->ai_protocol = h->ai_protocol;
    dev->ai_addrlen = h->ai_addrlen;
    dev->ai_canonname = h->ai_canonname ? strdup(h->ai_canonname) : NULL;
    dev->ai_addr = malloc(h->ai_addrlen);
    memcpy(dev->ai_addr, h->ai_addr, h->ai_addrlen);
    ((struct sockaddr *)dev->ai_addr)->sa_family =
        (sa_family_t)family_from_host(h->ai_addr->sa_family);
    *tail = dev;
    tail = &dev->ai_next;
  }
  freeaddrinfo(host_res);
  *res = head;
  return 0;
}

void __wince_ws2_freeaddrinfo(WINCE_ADDRINFO *res) {
  while (res != NULL) {
    WINCE_ADDRINFO *next = res->ai_next;
    free(res->ai_canonname);
    free(res->ai_addr);
    free(res);
    res = next;
  }
}

int __wince_ws2_getnameinfo(const void *addr, int addrlen, char *host,
                            int hostlen, char *serv, int servlen, int flags) {
  struct sockaddr_storage host_addr;
  addr_to_host(addr, addrlen, &host_addr);
  int host_flags = 0;
  if (flags & 0x01) host_flags |= NI_NOFQDN;
  if (flags & 0x02) host_flags |= NI_NUMERICHOST;
  if (flags & 0x04) host_flags |= NI_NAMEREQD;
  if (flags & 0x08) host_flags |= NI_NUMERICSERV;
  if (flags & 0x10) host_flags |= NI_DGRAM;
  int rc = getnameinfo((struct sockaddr *)&host_addr, (socklen_t)addrlen,
                       host, (socklen_t)hostlen, serv, (socklen_t)servlen,
                       host_flags);
  if (rc != 0) {
    wsa_last_error = 11001;
    return wsa_last_error;
  }
  return 0;
}

int __wince_ws2_gethostname(char *name, int namelen) {
  return gethostname(name, (size_t)namelen) == 0 ? 0 : fail();
}

/* coredll primitives socket.c/file.c use that host_posix_shim.c
 * does not provide. */
void Sleep(DWORD milliseconds) {
  struct timeval tv = {(time_t)(milliseconds / 1000),
                       (long)(milliseconds % 1000) * 1000};
  select(0, NULL, NULL, NULL, &tv);
}
int32_t InterlockedCompareExchange(volatile int32_t *target, int32_t exchange,
                                   int32_t comparand) {
  return __sync_val_compare_and_swap(target, comparand, exchange);
}
int32_t InterlockedExchange(volatile int32_t *target, int32_t value) {
  return __sync_lock_test_and_set(target, value);
}
