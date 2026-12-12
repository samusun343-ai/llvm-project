/*===-- dso_handle.c - weak __dso_handle for the LLVM libc sysroot -*- C -*-===*
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Static initialisers and libc++abi reference __dso_handle as the
 * __cxa_atexit registration key.  libc-min defines it in
 * src/atexit.c; LLVM libc does not define it at all (its
 * atexit.cpp provides __cxa_atexit/__cxa_finalize only), so a
 * program linked against the LLVM libc sysroot would fail with
 * an undefined __dso_handle.  The crt absorbs the difference
 * (design/libc-migration.md section 9): this weak definition
 * satisfies the LLVM libc link, and in a libc-min link the
 * strong definition in libc-min's atexit.o wins, so there is
 * never a duplicate-symbol error.  The value is only ever used
 * as an identity key, never dereferenced.
 *
 * This file must be its own archive member (dso_handle.o in
 * libwince-crt.a) so it is pulled only when referenced.
 *
 *===----------------------------------------------------------------------===*/

__attribute__((weak, visibility("hidden"))) void *__dso_handle =
    &__dso_handle;
