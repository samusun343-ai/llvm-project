/*===-- uuid/uuid.h - WinCE minimal libc ---------------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*/
/* Random (version 4) UUIDs from the device CSPRNG via getentropy()
 * (src/stdlib.c).  No time/MAC-based generation: there is no stable
 * node identity to embed, and version 1 would leak one. */
#ifndef _WINCE_LIBCMIN_UUID_UUID_H
#define _WINCE_LIBCMIN_UUID_UUID_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned char uuid_t[16];

void uuid_generate(uuid_t out);
void uuid_generate_random(uuid_t out);
/* Same as uuid_generate: no time-based variant exists here. */
void uuid_generate_time(uuid_t out);
/* Returns 0 on success (always, unless the CSPRNG fails, in which
 * case the UUID is zeroed and -1 is returned). */
int uuid_generate_time_safe(uuid_t out);
void uuid_clear(uuid_t uu);
int uuid_is_null(const uuid_t uu);
int uuid_compare(const uuid_t uu1, const uuid_t uu2);
void uuid_copy(uuid_t dst, const uuid_t src);
/* out must hold 37 bytes. */
void uuid_unparse(const uuid_t uu, char *out);
void uuid_unparse_lower(const uuid_t uu, char *out);
void uuid_unparse_upper(const uuid_t uu, char *out);
/* Returns 0 on success, -1 on a malformed string. */
int uuid_parse(const char *in, uuid_t uu);

#ifdef __cplusplus
}
#endif
#endif /* _WINCE_LIBCMIN_UUID_UUID_H */
