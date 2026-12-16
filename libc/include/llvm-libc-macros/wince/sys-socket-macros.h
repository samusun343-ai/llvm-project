//===-- WinCE sys/socket.h macros --------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_MACROS_WINCE_SYS_SOCKET_MACROS_H
#define LLVM_LIBC_MACROS_WINCE_SYS_SOCKET_MACROS_H

// Stage L5 (design/libc-migration.md, design/socket.md): POSIX does
// not fix the numeric values of AF_*/SOCK_*/SO_*/MSG_*, so WinCE
// adopts the Winsock values the device ws2.dll uses (AF_INET6 is
// 23, not the Linux 10).  That lets the OS layer pass options and
// flags through without translation tables and keeps
// sockaddr_in/sockaddr_in6 byte-identical to the device layout.
// Exceptions translated in the OS layer: SO_RCVTIMEO/SO_SNDTIMEO
// (struct timeval; CE ws2 rejects both with WSAENOPROTOOPT,
// measured 2026-12-12, so they are stored and enforced locally),
// SO_LINGER (device fields are 16-bit), SO_ERROR (WSA code ->
// errno), MSG_DONTWAIT/MSG_NOSIGNAL/MSG_WAITALL (no device
// equivalent).  Values are identical to the libc-min header this
// replaces in the sysroot.

#define AF_UNSPEC 0
#define AF_UNIX 1 // synthesised over loopback + marker files
#define AF_LOCAL AF_UNIX
#define AF_INET 2
#define AF_INET6 23 // Winsock value, see above
#define PF_UNSPEC AF_UNSPEC
#define PF_UNIX AF_UNIX
#define PF_INET AF_INET
#define PF_INET6 AF_INET6

#define SOCK_STREAM 1
#define SOCK_DGRAM 2
#define SOCK_RAW 3
#define SOCK_RDM 4
#define SOCK_SEQPACKET 5
// Linux-style creation flags, stripped by socket()/accept4().
#define SOCK_NONBLOCK 0x0800 // == O_NONBLOCK
#define SOCK_CLOEXEC 0x80000 // == O_CLOEXEC, no-op (no exec)

#define SHUT_RD 0
#define SHUT_WR 1
#define SHUT_RDWR 2

#define SOMAXCONN 0x7fffffff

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
#define SO_SNDTIMEO 0x1005 // struct timeval, local (see above)
#define SO_RCVTIMEO 0x1006 // struct timeval, local (see above)
#define SO_ERROR 0x1007    // errno value, translated
#define SO_TYPE 0x1008

#define MSG_OOB 0x01
#define MSG_PEEK 0x02
#define MSG_DONTROUTE 0x04
#define MSG_WAITALL 0x100   // implemented by looping in recv()
#define MSG_DONTWAIT 0x40   // implemented via FIONBIO toggling
#define MSG_NOSIGNAL 0x4000 // accepted, no-op: no SIGPIPE here
#define MSG_TRUNC 0x20
#define MSG_CTRUNC 0x08


// Ancillary data (SCM_RIGHTS same-process, SCM_CREDENTIALS).
#define SCM_RIGHTS 1
#define SCM_CREDENTIALS 2
#define SO_PASSCRED 16
#define CMSG_ALIGN(len) (((len) + sizeof(size_t) - 1) & ~(sizeof(size_t) - 1))
#define CMSG_LEN(len) (CMSG_ALIGN(sizeof(struct cmsghdr)) + (len))
#define CMSG_SPACE(len) (CMSG_ALIGN(sizeof(struct cmsghdr)) + CMSG_ALIGN(len))
#define CMSG_FIRSTHDR(mhdr) \
  ((mhdr)->msg_controllen >= sizeof(struct cmsghdr) \
       ? (struct cmsghdr *)(mhdr)->msg_control \
       : (struct cmsghdr *)0)
#define CMSG_NXTHDR(mhdr, cmsg) \
  ((char *)(cmsg) + CMSG_ALIGN((cmsg)->cmsg_len) + sizeof(struct cmsghdr) <= \
           (char *)(mhdr)->msg_control + (mhdr)->msg_controllen \
       ? (struct cmsghdr *)((char *)(cmsg) + CMSG_ALIGN((cmsg)->cmsg_len)) \
       : (struct cmsghdr *)0)
#define CMSG_DATA(cmsg) ((unsigned char *)((cmsg) + 1))

#endif // LLVM_LIBC_MACROS_WINCE_SYS_SOCKET_MACROS_H
