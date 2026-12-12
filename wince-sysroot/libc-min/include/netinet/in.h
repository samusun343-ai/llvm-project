/*===-- netinet/in.h - WinCE minimal libc (Phase 2c socket) -------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * sockaddr_in / sockaddr_in6 layouts are byte-identical to the
 * device ws2 layout (family is 16-bit, no length byte), so
 * src/socket.c passes them through without conversion.  The layout
 * is the long-standing Winsock/BSD one; field filling by the device
 * (accept/getsockname/getaddrinfo) is QEMU-unmeasured, see
 * design/socket.md.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_NETINET_IN_H
#define _WINCE_LIBCMIN_NETINET_IN_H

#include <stdint.h>
#include <sys/socket.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint16_t in_port_t;
typedef uint32_t in_addr_t;

struct in_addr {
  in_addr_t s_addr; /* network byte order */
};

struct sockaddr_in {
  sa_family_t sin_family;
  in_port_t sin_port; /* network byte order */
  struct in_addr sin_addr;
  unsigned char sin_zero[8];
};

struct in6_addr {
  union {
    uint8_t __u6_addr8[16];
    uint16_t __u6_addr16[8];
    uint32_t __u6_addr32[4];
  } __in6_u;
};
#define s6_addr __in6_u.__u6_addr8
#define s6_addr16 __in6_u.__u6_addr16
#define s6_addr32 __in6_u.__u6_addr32

struct sockaddr_in6 {
  sa_family_t sin6_family;
  in_port_t sin6_port;    /* network byte order */
  uint32_t sin6_flowinfo; /* network byte order */
  struct in6_addr sin6_addr;
  uint32_t sin6_scope_id;
};

extern const struct in6_addr in6addr_any;
extern const struct in6_addr in6addr_loopback;

#define INADDR_ANY ((in_addr_t)0x00000000u)
#define INADDR_LOOPBACK ((in_addr_t)0x7F000001u) /* host byte order */
#define INADDR_BROADCAST ((in_addr_t)0xFFFFFFFFu)
#define INADDR_NONE ((in_addr_t)0xFFFFFFFFu)
#define INET_ADDRSTRLEN 16
#define INET6_ADDRSTRLEN 46

#define IPPROTO_IP 0
#define IPPROTO_ICMP 1
#define IPPROTO_TCP 6
#define IPPROTO_UDP 17
#define IPPROTO_IPV6 41
#define IPPROTO_ICMPV6 58
#define IPPROTO_RAW 255

/* IP-level options (Winsock values, passed through). */
#define IP_OPTIONS 1
#define IP_TOS 3
#define IP_TTL 4
#define IP_MULTICAST_IF 9
#define IP_MULTICAST_TTL 10
#define IP_MULTICAST_LOOP 11
#define IP_ADD_MEMBERSHIP 12
#define IP_DROP_MEMBERSHIP 13
#define IPV6_V6ONLY 27

struct ip_mreq {
  struct in_addr imr_multiaddr;
  struct in_addr imr_interface;
};

uint16_t htons(uint16_t hostshort);
uint16_t ntohs(uint16_t netshort);
uint32_t htonl(uint32_t hostlong);
uint32_t ntohl(uint32_t netlong);

#ifdef __cplusplus
}
#endif
#endif
