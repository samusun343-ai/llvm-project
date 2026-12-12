/*===-- sys/socket.h - WinCE minimal libc (Phase 2c socket) -------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * BSD socket surface over the device ws2.dll (src/socket.c).  Sockets
 * are ordinary fds in the file.c fd table: read/write/close, dup,
 * fcntl(O_NONBLOCK), select and poll all work on them.
 *
 * Constant values: POSIX does not fix the numeric values of AF_*,
 * SOCK_*, SO_* or MSG_*, so this header adopts the Winsock values
 * where they exist (AF_INET6 is 23, not the Linux 10).  That lets
 * src/socket.c pass options and flags to ws2 without translation
 * tables, and keeps sockaddr_in/sockaddr_in6 byte-identical to the
 * device layout.  Code must use the symbolic names, as usual.
 * Exceptions handled in src/socket.c: SO_RCVTIMEO/SO_SNDTIMEO
 * (POSIX struct timeval; CE ws2 rejects both options with
 * WSAENOPROTOOPT, measured 2026-12-12, so they are stored and
 * enforced locally with a select wait, expiry = EAGAIN),
 * SO_LINGER (device uses 16-bit fields), SO_ERROR (device WSA
 * code -> errno), MSG_DONTWAIT/MSG_NOSIGNAL/MSG_WAITALL (no
 * device equivalent).
 *
 * No AF_UNIX: the device has no Unix-domain sockets, so socket()
 * fails with EAFNOSUPPORT for it.  socketpair() is synthesised over
 * a loopback TCP connection.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_SYS_SOCKET_H
#define _WINCE_LIBCMIN_SYS_SOCKET_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t socklen_t;
typedef uint16_t sa_family_t;

struct sockaddr {
  sa_family_t sa_family;
  char sa_data[14];
};

struct sockaddr_storage {
  sa_family_t ss_family;
  char __ss_pad[126];
};

#define AF_UNSPEC 0
#define AF_UNIX 1 /* not supported: socket() -> EAFNOSUPPORT */
#define AF_LOCAL AF_UNIX
#define AF_INET 2
#define AF_INET6 23 /* Winsock value, see header comment */
#define PF_UNSPEC AF_UNSPEC
#define PF_UNIX AF_UNIX
#define PF_INET AF_INET
#define PF_INET6 AF_INET6

#define SOCK_STREAM 1
#define SOCK_DGRAM 2
#define SOCK_RAW 3
#define SOCK_RDM 4
#define SOCK_SEQPACKET 5
/* Linux-style creation flags, stripped by socket()/accept4(). */
#define SOCK_NONBLOCK 0x0800 /* == O_NONBLOCK */
#define SOCK_CLOEXEC 0x80000 /* == O_CLOEXEC, no-op (no exec) */

#define SHUT_RD 0
#define SHUT_WR 1
#define SHUT_RDWR 2

#define SOL_SOCKET 0xFFFF
#define SO_DEBUG 0x0001
#define SO_ACCEPTCONN 0x0002
#define SO_REUSEADDR 0x0004
#define SO_KEEPALIVE 0x0008
#define SO_DONTROUTE 0x0010
#define SO_BROADCAST 0x0020
#define SO_LINGER 0x0080
#define SO_OOBINLINE 0x0100
#define SO_SNDBUF 0x1001
#define SO_RCVBUF 0x1002
#define SO_SNDTIMEO 0x1005 /* struct timeval, local (see above) */
#define SO_RCVTIMEO 0x1006 /* struct timeval, local (see above) */
#define SO_ERROR 0x1007    /* errno value, translated */
#define SO_TYPE 0x1008

struct linger {
  int l_onoff;
  int l_linger; /* seconds */
};

#define MSG_OOB 0x01
#define MSG_PEEK 0x02
#define MSG_DONTROUTE 0x04
#define MSG_WAITALL 0x100   /* implemented by looping in recv() */
#define MSG_DONTWAIT 0x40   /* implemented via FIONBIO toggling */
#define MSG_NOSIGNAL 0x4000 /* accepted, no-op: no SIGPIPE here */
#define MSG_TRUNC 0x20
#define MSG_CTRUNC 0x08

/* struct msghdr / sendmsg / recvmsg (no ancillary data: msg_control
 * must be NULL/0, otherwise EINVAL).  struct iovec is in <sys/uio.h>,
 * included here as POSIX permits. */
#include <sys/uio.h>

struct msghdr {
  void *msg_name;
  socklen_t msg_namelen;
  struct iovec *msg_iov;
  int msg_iovlen;
  void *msg_control;
  socklen_t msg_controllen;
  int msg_flags;
};

int socket(int domain, int type, int protocol);
int socketpair(int domain, int type, int protocol, int sv[2]);
int bind(int fd, const struct sockaddr *addr, socklen_t len);
int listen(int fd, int backlog);
int accept(int fd, struct sockaddr *addr, socklen_t *len);
int accept4(int fd, struct sockaddr *addr, socklen_t *len, int flags);
int connect(int fd, const struct sockaddr *addr, socklen_t len);
ssize_t send(int fd, const void *buf, size_t len, int flags);
ssize_t recv(int fd, void *buf, size_t len, int flags);
ssize_t sendto(int fd, const void *buf, size_t len, int flags,
               const struct sockaddr *addr, socklen_t addrlen);
ssize_t recvfrom(int fd, void *buf, size_t len, int flags,
                 struct sockaddr *addr, socklen_t *addrlen);
ssize_t sendmsg(int fd, const struct msghdr *msg, int flags);
ssize_t recvmsg(int fd, struct msghdr *msg, int flags);
int shutdown(int fd, int how);
int setsockopt(int fd, int level, int optname, const void *optval,
               socklen_t optlen);
int getsockopt(int fd, int level, int optname, void *optval,
               socklen_t *optlen);
int getsockname(int fd, struct sockaddr *addr, socklen_t *len);
int getpeername(int fd, struct sockaddr *addr, socklen_t *len);

#ifdef __cplusplus
}
#endif
#endif
