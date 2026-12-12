/*===-- netdb.h - WinCE minimal libc (Phase 2c socket) ------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * getaddrinfo/freeaddrinfo/getnameinfo over ws2 @52/@51/@56
 * (src/socket.c).  The device addrinfo layout is NOT exposed: its
 * ai_canonname/ai_addr order differs from the POSIX/glibc order this
 * header declares, so socket.c translates the device list into its
 * own allocation and freeaddrinfo() frees that.  AI_/NI_ values
 * are the Winsock ones (POSIX does not fix them) so hints pass
 * through; EAI_ codes are local negatives, gai_strerror() covers
 * them.  Numeric node strings and "localhost" are answered locally
 * when the device resolver fails, so loopback works with no DNS
 * configured (the QEMU case); other names go to the device.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_NETDB_H
#define _WINCE_LIBCMIN_NETDB_H

#include <netinet/in.h>
#include <stddef.h>
#include <sys/socket.h>

#ifdef __cplusplus
extern "C" {
#endif

struct addrinfo {
  int ai_flags;
  int ai_family;
  int ai_socktype;
  int ai_protocol;
  socklen_t ai_addrlen;
  struct sockaddr *ai_addr;
  char *ai_canonname;
  struct addrinfo *ai_next;
};

#define AI_PASSIVE 0x0001
#define AI_CANONNAME 0x0002
#define AI_NUMERICHOST 0x0004
#define AI_NUMERICSERV 0x0008
#define AI_ALL 0x0100
#define AI_ADDRCONFIG 0x0400
#define AI_V4MAPPED 0x0800

#define NI_MAXHOST 1025
#define NI_MAXSERV 32
#define NI_NOFQDN 0x01
#define NI_NUMERICHOST 0x02
#define NI_NAMEREQD 0x04
#define NI_NUMERICSERV 0x08
#define NI_DGRAM 0x10

#define EAI_BADFLAGS (-1)
#define EAI_NONAME (-2)
#define EAI_AGAIN (-3)
#define EAI_FAIL (-4)
#define EAI_FAMILY (-6)
#define EAI_SOCKTYPE (-7)
#define EAI_SERVICE (-8)
#define EAI_MEMORY (-10)
#define EAI_SYSTEM (-11)
#define EAI_OVERFLOW (-12)

int getaddrinfo(const char *node, const char *service,
                const struct addrinfo *hints, struct addrinfo **res);
void freeaddrinfo(struct addrinfo *res);
const char *gai_strerror(int errcode);
int getnameinfo(const struct sockaddr *addr, socklen_t addrlen, char *host,
                socklen_t hostlen, char *serv, socklen_t servlen, int flags);

/* Legacy resolver surface, synthesised over getaddrinfo (the device
 * gethostbyname @54 returns a device-owned hostent whose layout we
 * do not rely on).  Results live in thread-local storage. */
struct hostent {
  char *h_name;
  char **h_aliases;
  int h_addrtype;
  int h_length;
  char **h_addr_list;
};
#define h_addr h_addr_list[0]

extern int h_errno;
#define HOST_NOT_FOUND 1
#define TRY_AGAIN 2
#define NO_RECOVERY 3
#define NO_DATA 4

struct hostent *gethostbyname(const char *name);
struct hostent *gethostbyaddr(const void *addr, socklen_t len, int type);
const char *hstrerror(int err);

struct servent {
  char *s_name;
  char **s_aliases;
  int s_port; /* network byte order */
  char *s_proto;
};
/* Numeric service only; named services need a database the device
 * lookup (getservbyname @60) is not wired to yet -- returns NULL
 * for names.  See design/socket.md. */
struct servent *getservbyname(const char *name, const char *proto);
struct servent *getservbyport(int port, const char *proto);

#ifdef __cplusplus
}
#endif
#endif
