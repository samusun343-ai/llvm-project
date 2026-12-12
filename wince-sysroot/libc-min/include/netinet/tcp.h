/*===-- netinet/tcp.h - WinCE minimal libc (Phase 2c socket) ------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_NETINET_TCP_H
#define _WINCE_LIBCMIN_NETINET_TCP_H

#ifdef __cplusplus
extern "C" {
#endif

#define TCP_NODELAY 0x0001 /* Winsock value, passed through */
#define TCP_MAXSEG 0x0002

#ifdef __cplusplus
}
#endif
#endif
