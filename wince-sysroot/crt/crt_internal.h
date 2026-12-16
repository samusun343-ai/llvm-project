//===-- crt_internal.h - crt0 <-> libc-min contract --------------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The initialisation contract between crt0 (crt/) and the C library
// (libc-min/ now, LLVM libc from Phase 1c). crt0 owns the process entry
// points and the .CRT$X* initialiser walk; the library owns atexit
// registration, stdio, malloc and errno. Neither side reaches into the
// other's internals beyond the functions declared here.
//
// Initialisation order (next-stage.md 2.1):
//   1. __wince_libc_init()          - fd table, cwd, stdio defaults
//   2. .CRT$XIA..XIZ, .CRT$XCA..XCZ - C / C++ static initialisers
//   3. main / WinMain
//   4. __wince_libc_fini(code)      - atexit chain, stdio flush,
//                                     .CRT$XPA..XPZ / XTA..XTZ are run
//                                     by crt0 around this call
//   5. __wince_exit_process(code)   - never returns (or entry returns)
//
// When LLVM libc replaces libc-min, it provides these same three entry
// points from its OSUtil/wince layer and crt0 is unchanged.
//
//===----------------------------------------------------------------------===//

#ifndef _WINCE_CRT_INTERNAL_H
#define _WINCE_CRT_INTERNAL_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Provided by the C library. module_path_utf8 is the full path of the
 * executable in UTF-8 (may be empty); the library uses its directory as
 * the initial emulated current directory. */
void __wince_libc_init(const char *module_path_utf8);

/* Run the atexit/__cxa_atexit chain in reverse order and flush stdio.
 * Called exactly once, by crt0 on normal return from main/WinMain and
 * by exit(). Re-entrant calls (exit() from an atexit handler) are
 * guarded inside the library. */
void __wince_libc_fini(void);

/* Clear the init/fini latches after __wince_libc_fini so the same
 * image can initialise again.  Only the DLL crt (crt0_dll.c) calls
 * this, after DLL_PROCESS_DETACH, so FreeLibrary + LoadLibrary
 * re-runs initialisers even if the loader kept the image mapped.
 * State that cannot be rewound (malloc arenas, emutls slots, leaked
 * handles) is documented in crt0_dll.c. */
void __wince_libc_reset_after_fini(void);

/* Terminate the process with the given code; never returns.
 * There is no ExitProcess export on this device, so the implementation
 * (libc-min/src/exit.c) tries the candidates documented in
 * crt/README.md. Returning from the entry point is the other path and
 * is what crt0 does when main/WinMain returns normally. */
__attribute__((noreturn)) void __wince_exit_process(int code);

/* Build argc/argv (UTF-8). argv[0] comes from GetModuleFileNameW, the
 * rest from splitting GetCommandLineW with Windows quoting rules.
 * Storage is allocated with malloc and intentionally never freed.
 * Returns 0 on success. Implemented in crt/argv.c; needs malloc, so it
 * runs after __wince_libc_init(). */
int __wince_build_argv(int *argc_out, char ***argv_out, char *module_path_utf8,
                       size_t module_path_cap);

/* Spawn descriptor path, set by __wince_build_argv when the last
 * command-line token is --wince-spawn-desc=<path> (the token is
 * removed from argv).  __wince_libc_init applies and deletes the
 * descriptor (cwd/env/stdio for posix_spawn children; see
 * libc process.h).  NULL for a normally launched process. */
extern const char *__wince_spawn_desc_path;

/* Environment: WinCE has no environment block. The library keeps an
 * initially-empty table; environ points at it. */
extern char **environ;

/* Emulated TLS thread registration, provided by compiler-rt builtins
 * (emutls.c, WinCE branch).  WinCE has no TlsAlloc/TlsFree and no
 * GetCurrentThreadId, so a thread is identified by its stack range:
 * the pthread layer (libc-min/src/pthread.c, Phase 2b) registers
 * [stack_low, stack_high) from its CreateThread trampoline and
 * unregisters on thread exit, after thread_local destructors have
 * run.  Threads created directly with CreateThread stay
 * unregistered and share the default context (see emutls.c).
 * Referencing these pulls emutls.o from builtins. */
void *__wince_emutls_register_thread(void *stack_low, void *stack_high);
void __wince_emutls_unregister_thread(void *handle);

#ifdef __cplusplus
}
#endif

#endif /* _WINCE_CRT_INTERNAL_H */
