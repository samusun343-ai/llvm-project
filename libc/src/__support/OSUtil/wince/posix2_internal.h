//===-- WinCE POSIX completion layer: shared internals ------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// One registry for every posix2 EXT object, dispatched by the id
// tag in ext_shim.h.  posix2_shim.cpp owns the registry and the
// __wince_posix2_ext_* hooks; the per-area files own their object
// payloads (allocated separately, pointed to by Object::payload)
// and register read/write/close/ready behaviour through the
// Ops table for their tag.

#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_POSIX2_INTERNAL_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_POSIX2_INTERNAL_H

#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/ext_shim.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/__support/OSUtil/wince/posix.h"
#include "src/__support/OSUtil/wince/posix2.h"
#include "src/__support/macros/config.h"

#include "hdr/errno_macros.h"

#include <stddef.h>
#include <stdint.h>

extern "C" char **environ;
extern "C" char *getenv(const char *name);
extern "C" int setenv(const char *name, const char *value, int overwrite);
extern "C" int raise(int sig);
extern "C" [[noreturn]] void __wince_exit_process(int code);

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace posix2 {
namespace internal {

// --- small helpers (no libc string dependency, as in ext.cpp) -------------
inline size_t str_len(const char *s) {
  size_t n = 0;
  while (s[n] != '\0')
    ++n;
  return n;
}
inline bool str_eq(const char *a, const char *b) {
  size_t i = 0;
  while (a[i] != '\0' && a[i] == b[i])
    ++i;
  return a[i] == b[i];
}
inline bool str_prefix(const char *s, const char *prefix) {
  for (size_t i = 0; prefix[i] != '\0'; ++i)
    if (s[i] != prefix[i])
      return false;
  return true;
}
inline void mem_copy(void *dst, const void *src, size_t n) {
  auto *d = static_cast<unsigned char *>(dst);
  const auto *s = static_cast<const unsigned char *>(src);
  for (size_t i = 0; i < n; ++i)
    d[i] = s[i];
}
inline void mem_zero(void *dst, size_t n) {
  auto *d = static_cast<unsigned char *>(dst);
  for (size_t i = 0; i < n; ++i)
    d[i] = 0;
}
inline char *str_dup(const char *s) {
  if (s == nullptr)
    return nullptr;
  size_t n = str_len(s);
  auto *out = static_cast<char *>(heap_alloc(n + 1));
  if (out != nullptr)
    mem_copy(out, s, n + 1);
  return out;
}
inline char *str_cat3(const char *a, const char *b, const char *c) {
  size_t na = str_len(a), nb = str_len(b), nc = str_len(c);
  auto *out = static_cast<char *>(heap_alloc(na + nb + nc + 1));
  if (out == nullptr)
    return nullptr;
  mem_copy(out, a, na);
  mem_copy(out + na, b, nb);
  mem_copy(out + na + nb, c, nc + 1);
  return out;
}
// Decimal append into a fixed buffer; returns new length.
inline size_t append_u32(char *buf, size_t len, uint32_t v) {
  char digits[12];
  size_t nd = 0;
  do {
    digits[nd++] = static_cast<char>('0' + v % 10);
    v /= 10;
  } while (v != 0);
  while (nd > 0)
    buf[len++] = digits[--nd];
  buf[len] = '\0';
  return len;
}
inline size_t append_i32(char *buf, size_t len, int32_t v) {
  if (v < 0) {
    buf[len++] = '-';
    buf[len] = '\0';
    return append_u32(buf, len, static_cast<uint32_t>(-static_cast<int64_t>(v)));
  }
  return append_u32(buf, len, static_cast<uint32_t>(v));
}
inline size_t append_i64(char *buf, size_t len, int64_t v) {
  if (v < 0) {
    buf[len++] = '-';
    buf[len] = '\0';
    v = -v;
  }
  char digits[24];
  size_t nd = 0;
  uint64_t u = static_cast<uint64_t>(v);
  do {
    digits[nd++] = static_cast<char>('0' + u % 10);
    u /= 10;
  } while (u != 0);
  while (nd > 0)
    buf[len++] = digits[--nd];
  buf[len] = '\0';
  return len;
}
inline bool parse_i64(const char *s, int64_t *out) {
  if (s == nullptr || *s == '\0')
    return false;
  bool neg = false;
  if (*s == '-') {
    neg = true;
    ++s;
  }
  int64_t v = 0;
  bool any = false;
  for (; *s >= '0' && *s <= '9'; ++s) {
    v = v * 10 + (*s - '0');
    any = true;
  }
  if (!any)
    return false;
  *out = neg ? -v : v;
  return true;
}

int64_t monotonic_ns();
int64_t realtime_ns();
void sleep_ms(int ms);

// Temp directory as resolved '/'-path (fd.h temp_dir_path wrapper
// with a static fallback buffer per call site is unsafe; this
// returns a heap copy).
char *temp_dir_dup();
// "<temp>/.wince-<leaf>" heap copy.
char *temp_file_path(const char *leaf);

// Whole-file helpers over the fd layer (resolved or relative).
int write_file(const char *path, const void *data, size_t len, bool append);
int read_file(const char *path, unsigned char **data_out, size_t *len_out);
bool file_exists(const char *path);

// --- object registry ---------------------------------------------------------
struct Object {
  uint32_t tag = 0;
  bool nonblock = false;
  void *payload = nullptr;
  void (*destroy)(void *payload) = nullptr;
  // read/write: bytes or -1 with *error; ready: mask 1/2/4.
  int64_t (*read)(Object *obj, void *buf, size_t count, int nonblock,
                  int *error) = nullptr;
  int64_t (*write)(Object *obj, const void *buf, size_t count, int nonblock,
                   int *error) = nullptr;
  int (*ready)(Object *obj, int want_mask) = nullptr;
};

void lock();
void unlock();
// Register obj (heap-owned) and allocate its EXT fd.  On failure
// destroys obj and returns -errno.
int alloc_object_fd(Object *obj, int flags, bool readable, bool writable,
                    const char *path);
// Lookup by fd; nullptr when not a posix2 object of `tag`
// (tag 0 = any).  The pointer is stable until close; callers that
// block must re-lookup after waking (close may race), as ext.cpp does.
Object *object_of_fd(int fd, uint32_t tag);
Object *object_of_id(uintptr_t id);
// Readiness of any fd (legacy EXT, socket, file, posix2): mask
// 1=read 2=write 4=error.  Implemented over ext's fd_ready hook.
int fd_ready_mask(int fd, int want_mask);

// Start a detached helper thread; returns false on failure.
// Cooperative checkpoint + seccomp evaluation (posix2_debug.cpp).
void checkpoint_syscall(int nr, uint64_t a0, uint64_t a1, uint64_t a2);

bool mount_readonly_for(const char *resolved);
const char *ns_hostname_or_null();
int ns_set_hostname(const char *name);

bool spawn_thread(DWORD (*fn)(void *), void *arg, size_t stack_size);

// Named mutex (cross-process serialisation for mq/mount files).
HANDLE named_mutex(const char *name); // nullptr on failure
void mutex_lock(HANDLE mutex);
void mutex_unlock(HANDLE mutex);

} // namespace internal
} // namespace posix2
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_POSIX2_INTERNAL_H
