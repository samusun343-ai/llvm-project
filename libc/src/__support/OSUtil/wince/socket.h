//===-- WinCE socket layer over ws2.dll -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Stage L5 of the libc-min -> LLVM libc migration
// (design/libc-migration.md, design/socket.md): the BSD socket
// surface over the device ws2.dll, ported from libc-min/src/
// socket.c with its semantics unchanged.  Sockets live in the fd
// table (FdKind::SOCKET), so read/write/close/dup/dup2/
// fcntl(O_NONBLOCK)/select/poll all work on them.
//
// This layer is a separate object library (socket_impl), NOT part
// of wince_util: the fd table and startup reach it only through
// weak hooks (__wince_socket_read/write/close/set_nonblock/
// fionread, __wince_socket_fini), and the socket entrypoints are
// the only strong references.  A program that never uses sockets
// therefore pulls neither this object nor a ws2.dll import.
//
// Functions follow public POSIX semantics: -1 (or nullptr) on
// failure with libc_errno set, except the getaddrinfo family,
// which returns an EAI_* code.  The entrypoints in src/sys/socket/
// wince/, src/sys/select/wince/, src/poll/wince/, src/netdb/wince/
// and src/unistd/wince/ (pipe/gethostname) are thin wrappers.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_SOCKET_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_SOCKET_H

#include "hdr/types/fd_set.h"
#include "hdr/types/nfds_t.h"
#include "hdr/types/sigset_t.h"
#include "hdr/types/socklen_t.h"
#include "hdr/types/ssize_t.h"
#include "hdr/types/struct_addrinfo.h"
#include "hdr/types/struct_hostent.h"
#include "hdr/types/struct_msghdr.h"
#include "hdr/types/struct_pollfd.h"
#include "hdr/types/struct_servent.h"
#include "hdr/types/struct_sockaddr.h"
#include "hdr/types/struct_timespec.h"
#include "hdr/types/struct_timeval.h"
#include "src/__support/macros/config.h"

#include <stddef.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {

// sys/socket.h surface.  AF_/SOCK_/SO_/MSG_ values are the
// Winsock ones (see wince/sys-socket-macros.h); SO_RCVTIMEO and
// SO_SNDTIMEO are stored and enforced locally because CE ws2
// rejects both options with WSAENOPROTOOPT (measured).
int sock_socket(int domain, int type, int protocol);
int sock_socketpair(int domain, int type, int protocol, int sv[2]);
int sock_bind(int fd, const struct sockaddr *addr, socklen_t len);
int sock_listen(int fd, int backlog);
int sock_accept4(int fd, struct sockaddr *addr, socklen_t *len, int flags);
int sock_connect(int fd, const struct sockaddr *addr, socklen_t len);
ssize_t sock_send(int fd, const void *buf, size_t len, int flags);
ssize_t sock_sendto(int fd, const void *buf, size_t len, int flags,
                    const struct sockaddr *addr, socklen_t addrlen);
ssize_t sock_sendmsg(int fd, const struct msghdr *msg, int flags);
ssize_t sock_recv(int fd, void *buf, size_t len, int flags);
ssize_t sock_recvfrom(int fd, void *buf, size_t len, int flags,
                      struct sockaddr *addr, socklen_t *addrlen);
ssize_t sock_recvmsg(int fd, struct msghdr *msg, int flags);
int sock_shutdown(int fd, int how);
int sock_setsockopt(int fd, int level, int optname, const void *optval,
                    socklen_t optlen);
int sock_getsockopt(int fd, int level, int optname, void *optval,
                    socklen_t *optlen);
int sock_getsockname(int fd, struct sockaddr *addr, socklen_t *len);
int sock_getpeername(int fd, struct sockaddr *addr, socklen_t *len);

// sys/select.h + poll.h surface.  Socket fds go to ws2 select
// (in 64-socket chunks when a set exceeds the device fd_set);
// regular files/directories/debug output are always ready in the
// direction they support.  sigmask is accepted and ignored.
int sock_select(int nfds, fd_set *readfds, fd_set *writefds,
                fd_set *exceptfds, struct timeval *timeout);
int sock_pselect(int nfds, fd_set *readfds, fd_set *writefds,
                 fd_set *exceptfds, const struct timespec *timeout,
                 const sigset_t *sigmask);
int sock_poll(struct pollfd *fds, nfds_t nfds, int timeout);
int sock_ppoll(struct pollfd *fds, nfds_t nfds,
               const struct timespec *timeout, const sigset_t *sigmask);

// netdb.h surface.  Numeric nodes, "localhost" and NULL nodes are
// answered locally so loopback works with no DNS configured;
// other names go to the device resolver, whose addrinfo layout
// is translated into the POSIX one.  hostent/servent results
// live in thread-local storage.
int sock_getaddrinfo(const char *node, const char *service,
                     const struct addrinfo *hints, struct addrinfo **res);
void sock_freeaddrinfo(struct addrinfo *res);
const char *sock_gai_strerror(int errcode);
int sock_getnameinfo(const struct sockaddr *addr, socklen_t addrlen,
                     char *host, socklen_t hostlen, char *serv,
                     socklen_t servlen, int flags);
struct hostent *sock_gethostbyname(const char *name);
struct hostent *sock_gethostbyaddr(const void *addr, socklen_t len, int type);
const char *sock_hstrerror(int err);
struct servent *sock_getservbyname(const char *name, const char *proto);
struct servent *sock_getservbyport(int port, const char *proto);

// unistd.h surface that needs ws2: pipe is a loopback socketpair
// (both ends bidirectional, no SIGPIPE; the wakeup-pipe pattern
// works and EOF arrives when the other end closes).
int sock_pipe(int pipefd[2]);
int sock_pipe2(int pipefd[2], int flags);
int sock_pipe_msvc(int pipefd[2], unsigned int psize, int mode); // _pipe
int sock_gethostname(char *name, size_t len);

} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_SOCKET_H
