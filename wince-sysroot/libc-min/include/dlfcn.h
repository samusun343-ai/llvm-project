/*===-- dlfcn.h - WinCE minimal libc (Phase 2c) -------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * dlopen/dlsym over LoadLibraryW/GetProcAddressA (src/posix.c).
 * Paths are UTF-8 at this boundary and converted to UTF-16 for the
 * OS; a bare module name (no separator) is passed through for the
 * system search, a path with separators resolves against the
 * emulated cwd.  RTLD_LAZY/RTLD_NOW/RTLD_LOCAL/RTLD_GLOBAL are
 * accepted and ignored (the loader binds eagerly and process-wide).
 * Extension: a dlsym name of the form "#<ordinal>" resolves by
 * ordinal, which is how coredll entry points are reliably reached
 * on this device.  dlopen(NULL) returns the main module.
 * RTLD_DEFAULT searches coredll only; RTLD_NEXT is unsupported.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_DLFCN_H
#define _WINCE_LIBCMIN_DLFCN_H

#define RTLD_LAZY 0x0001
#define RTLD_NOW 0x0002
#define RTLD_LOCAL 0x0004
#define RTLD_GLOBAL 0x0008
#define RTLD_NOLOAD 0x0010
#define RTLD_DEFAULT ((void *)0)
#define RTLD_NEXT ((void *)-1)

#ifdef __cplusplus
extern "C" {
#endif

void *dlopen(const char *filename, int flags);
void *dlsym(void *handle, const char *symbol);
int dlclose(void *handle);
char *dlerror(void);

#ifdef __cplusplus
}
#endif
#endif
