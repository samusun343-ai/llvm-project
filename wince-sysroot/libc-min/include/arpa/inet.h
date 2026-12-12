/*===-- arpa/inet.h - WinCE minimal libc (Phase 2c socket) --------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * inet_pton/inet_ntop have no ws2 export on this device (checked
 * against the generated ws2.def, 82 exports), so they -- and the
 * inet_addr/inet_aton/inet_ntoa family -- are implemented in
 * src/socket.c.  Byte-order helpers are also local (the device is
 * little-endian; ws2 htonl/htons @64/@65 are not imported).
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_ARPA_INET_H
#define _WINCE_LIBCMIN_ARPA_INET_H

#include <netinet/in.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

int inet_pton(int af, const char *src, void *dst);
const char *inet_ntop(int af, const void *src, char *dst, size_t size);
in_addr_t inet_addr(const char *cp);
int inet_aton(const char *cp, struct in_addr *addr);
char *inet_ntoa(struct in_addr in); /* thread-local static buffer */

#ifdef __cplusplus
}
#endif
#endif
