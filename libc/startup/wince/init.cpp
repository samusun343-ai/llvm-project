//===-- WinCE libc initialisation/finalisation for crt0 ---------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Implements the crt0 contract (wince-sysroot/crt/crt_internal.h),
// identical to libc-min/src/init.c so crt0 links against either
// libc unchanged:
//
//   __wince_libc_init(module_path_utf8)  fd table, cwd, stdio defaults
//   __wince_libc_fini()                  atexit chain, stdio flush,
//                                        fd table close; idempotent
//   __wince_libc_reset_after_fini()      DLL unload/reload only
//
// atexit/__cxa_atexit themselves are LLVM libc's (src/stdlib/
// atexit.cpp); fini runs them via __cxa_finalize(nullptr).  A stdio
// flush handler is registered first at init, so it runs last among
// atexit handlers on both the exit() and fini paths (LLVM libc's
// exit() does not flush stdio itself; the result-file mechanism
// depends on the flush).
//
// Weak hooks keep optional layers out of programs that do not use
// them: __wince_pthread_init_main (pthread stage) and
// __wince_socket_fini (socket stage) are only present when those
// layers are linked in.
//
//===----------------------------------------------------------------------===//

#include "config/wince/app.h"
#include "hdr/types/FILE.h"
#include "src/__support/File/file.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/process.h"
#include "src/__support/macros/config.h"

extern "C" {

// Provided by src/stdlib/atexit.cpp.
int __cxa_atexit(void (*callback)(void *), void *payload, void *dso);
void __cxa_finalize(void *dso);

// Weak: only present when the pthread layer is linked in.
extern void __wince_pthread_init_main(void) __attribute__((weak));
// Weak: only present when the socket layer is linked in.
extern void __wince_socket_fini(void) __attribute__((weak));
// Weak: set by crt argv.c when this process was spawned with a
// descriptor (posix_spawn cwd/env/stdio); absent in DLL images.
extern const char *__wince_spawn_desc_path __attribute__((weak));
// Strong, not weak: a weak reference to a public symbol creates
// a COFF weak-external definition that satisfies the symbol, so
// the archive members defining getenv/setenv are never extracted
// and strong references elsewhere (spawn descriptor application,
// user code) bind to address 0.  process.cpp already references
// both strongly, so the environment manager is in every program
// that links the spawn layer regardless; TMPDIR seeding below
// can therefore run unconditionally.
extern char *getenv(const char *name) noexcept;
extern int setenv(const char *name, const char *value, int overwrite) noexcept;

// Std streams through private weak hooks defined in the same TUs
// as stdout/stderr themselves: weak-referencing the public
// stdout/stderr variables directly would poison them the same
// way (a program using stdout without another strong reference
// from its own object would dereference address 0).  The hooks
// resolve whenever the stream TU is pulled in, and stay null in
// a program that never references stdio.
extern FILE *__wince_stdout_file(void) __attribute__((weak));
extern FILE *__wince_stderr_file(void) __attribute__((weak));

// errno accessor compatibility: libc-min provided the glibc name;
// libc++ and OSS may reference it.  LLVM libc's cell is
// __llvm_libc_errno (src/errno/libc_errno.cpp).
int *__llvm_libc_errno(void);
int *__errno_location(void) { return __llvm_libc_errno(); }

// stdio redirection compatibility (QEMU result-file mechanism):
// same contract as libc-min's __wince_stdio_set_file.
int __wince_stdio_set_file(int fd, const char *path_utf8, int mode) {
  int rc = LIBC_NAMESPACE::wince::stdio_set_file(fd, path_utf8, mode);
  if (rc != 0) {
    *__llvm_libc_errno() = rc;
    return -1;
  }
  return 0;
}

} // extern "C"

namespace LIBC_NAMESPACE_DECL {
// No startup environment on WinCE: env_ptr stays null and the
// environment table starts empty.
AppProperties app;
} // namespace LIBC_NAMESPACE_DECL

namespace {

bool libc_initialised = false;
bool libc_finalised = false;

void flush_stdio(void *) {
  using namespace LIBC_NAMESPACE;
  File::lock_list();
  for (File *f = File::get_first_file(); f != nullptr; f = f->get_next())
    f->flush();
  File::unlock_list();
  // Std streams are not on the File list.
  if (&__wince_stdout_file != nullptr && __wince_stdout_file() != nullptr)
    reinterpret_cast<File *>(__wince_stdout_file())->flush();
  if (&__wince_stderr_file != nullptr && __wince_stderr_file() != nullptr)
    reinterpret_cast<File *>(__wince_stderr_file())->flush();
}

} // namespace

extern "C" void __wince_libc_init(const char *module_path_utf8) {
  if (libc_initialised)
    return;
  libc_initialised = true;
  // Register the main thread with emutls before any static
  // initialiser can touch a thread_local (pthread stage hook).
  if (&__wince_pthread_init_main != nullptr)
    __wince_pthread_init_main();
  // Pre-allocate this thread's errno emutls slot while malloc
  // works: malloc sets errno on failure, and if that first errno
  // access had to allocate the emutls slot through the failing
  // malloc, it would recurse.
  (void)*__llvm_libc_errno();
  LIBC_NAMESPACE::wince::fd_init(module_path_utf8);
  // posix_spawn child setup (cwd/env/stdio from the descriptor
  // crt0 stripped from argv) must land before static initialisers
  // or main observe any of them.  Strong reference on purpose:
  // a child that never spawns still needs its own stdio applied.
  if (&__wince_spawn_desc_path != nullptr &&
      __wince_spawn_desc_path != nullptr)
    LIBC_NAMESPACE::wince::proc_apply_spawn_descriptor(
        __wince_spawn_desc_path);
  // Seed TMPDIR from the OS temp path so temp_dir() consumers
  // (Rust std falls back to /tmp, which does not exist here) get
  // a real directory.  A descriptor-provided TMPDIR wins.
  if (getenv("TMPDIR") == nullptr) {
    LIBC_NAMESPACE::wince::WCHAR wide_temp[256];
    LIBC_NAMESPACE::wince::DWORD got = GetTempPathW(256, wide_temp);
    if (got > 0 && got < 256) {
      char temp_utf8[512];
      __wince_utf16_to_utf8(temp_utf8, sizeof(temp_utf8), wide_temp);
      for (char *c = temp_utf8; *c != '\0'; ++c)
        if (*c == '\\')
          *c = '/';
      setenv("TMPDIR", temp_utf8, 0);
    }
  }
  // First registered, so it runs last: user atexit handlers may
  // still write to stdio.
  __cxa_atexit(&flush_stdio, nullptr, nullptr);
}

extern "C" void __wince_libc_fini(void) {
  if (libc_finalised)
    return;
  libc_finalised = true;
  __cxa_finalize(nullptr); // atexit chain, flush handler last
  LIBC_NAMESPACE::wince::fd_fini();
  if (&__wince_socket_fini != nullptr)
    __wince_socket_fini();
}

extern "C" void __wince_libc_reset_after_fini(void) {
  // DLL unload/reload only (crt0_dll.c).  The atexit registry has
  // been drained by fini and the fd table closed; clearing the
  // latches lets a later __wince_libc_init re-seed both.
  libc_initialised = false;
  libc_finalised = false;
}
