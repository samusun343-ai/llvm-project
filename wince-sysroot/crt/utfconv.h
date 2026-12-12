//===-- utfconv.h - UTF-16 <-> UTF-8 boundary conversion ---------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Internal encoding is UTF-8, the OS boundary is UTF-16 (design.md).
// Conversion is implemented here instead of calling
// WideCharToMultiByte/MultiByteToWideChar (both exist on the device,
// @197/@196) so that behaviour for invalid sequences is defined by us
// and identical in crt0, libc-min and the future LLVM libc OS layer.
// Invalid input produces U+FFFD and conversion continues.
//
// This file is part of the OS-support layer that LLVM libc's
// src/__support/OSUtil/wince/ will absorb in Phase 1c; the function
// signatures are the boundary, callers must not depend on internals.
//
//===----------------------------------------------------------------------===//

#ifndef _WINCE_CRT_UTFCONV_H
#define _WINCE_CRT_UTFCONV_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Number of UTF-8 bytes needed for a NUL-terminated UTF-16 string,
 * excluding the terminator. src must not be NULL. */
size_t __wince_utf16_to_utf8_len(const uint16_t *src);

/* Convert into dst (capacity dst_cap bytes, always NUL-terminated when
 * dst_cap > 0). Returns bytes written excluding the terminator; if the
 * output does not fit it is truncated at a code-point boundary. */
size_t __wince_utf16_to_utf8(char *dst, size_t dst_cap, const uint16_t *src);

/* Same, for a bounded UTF-16 input of src_units code units (no NUL
 * required). Embedded NULs convert to U+0000 bytes. */
size_t __wince_utf16n_to_utf8(char *dst, size_t dst_cap, const uint16_t *src,
                              size_t src_units);

/* Number of UTF-16 code units needed for a NUL-terminated UTF-8 string,
 * excluding the terminator. */
size_t __wince_utf8_to_utf16_len(const char *src);

/* Convert into dst (capacity dst_cap code units, always NUL-terminated
 * when dst_cap > 0). Returns units written excluding the terminator. */
size_t __wince_utf8_to_utf16(uint16_t *dst, size_t dst_cap, const char *src);

#ifdef __cplusplus
}
#endif

#endif /* _WINCE_CRT_UTFCONV_H */
