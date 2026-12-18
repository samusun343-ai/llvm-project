//===-- WinCE POSIX completion layer: EXT shim + registry ---------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The posix2 side of ext_shim.h: one registry for kqueue/mqueue/
// fanotify/perf/io_uring/bpf/landlock/namespace objects, dispatched
// by id tag from ext.cpp's __wince_ext_* definitions.  Also the
// shared helpers (temp files, whole-file I/O, named mutexes,
// helper threads) the per-area files build on.

#include "src/__support/OSUtil/wince/posix2_internal.h"

#include "src/__support/OSUtil/wince/process.h"
#include "src/__support/time/wince/clock_impl.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace posix2 {
namespace internal {

int64_t monotonic_ns() { return wince::monotonic_ns(); }
int64_t realtime_ns() { return wince::realtime_ns(); }
void sleep_ms(int ms) { ::Sleep(static_cast<DWORD>(ms)); }

char *temp_dir_dup() {
  char buf[512];
  char *got = temp_dir_path(buf, sizeof(buf));
  if (got == nullptr)
    return str_dup("/");
  // Normalise: no trailing slash (except root).
  size_t n = str_len(got);
  while (n > 1 && got[n - 1] == '/')
    got[--n] = '\0';
  return str_dup(got);
}

char *temp_file_path(const char *leaf) {
  char *dir = temp_dir_dup();
  if (dir == nullptr)
    return nullptr;
  char *out = str_cat3(dir, "/.wince-", leaf);
  heap_free(dir);
  return out;
}

int write_file(const char *path, const void *data, size_t len, bool append) {
  int flags = O_WRONLY_V | O_CREAT_V | (append ? O_APPEND_V : O_TRUNC_V);
  auto fd_or = fd_open_flags(AT_FDCWD_VALUE, path, flags);
  if (!fd_or.has_value())
    return fd_or.error();
  int fd = fd_or.value();
  const auto *bytes = static_cast<const unsigned char *>(data);
  size_t done = 0;
  int rc = 0;
  while (done < len) {
    IoResult r = fd_write(fd, bytes + done, len - done);
    if (r.error != 0) {
      rc = r.error;
      break;
    }
    if (r.value == 0) {
      rc = EIO;
      break;
    }
    done += r.value;
  }
  fd_close(fd);
  return rc;
}

int read_file(const char *path, unsigned char **data_out, size_t *len_out) {
  *data_out = nullptr;
  *len_out = 0;
  auto fd_or = fd_open_flags(AT_FDCWD_VALUE, path, O_RDONLY_V);
  if (!fd_or.has_value())
    return fd_or.error();
  int fd = fd_or.value();
  size_t cap = 4096, len = 0;
  auto *data = static_cast<unsigned char *>(heap_alloc(cap));
  if (data == nullptr) {
    fd_close(fd);
    return ENOMEM;
  }
  int rc = 0;
  for (;;) {
    if (len == cap) {
      auto *grown = static_cast<unsigned char *>(heap_alloc(cap * 2));
      if (grown == nullptr) {
        rc = ENOMEM;
        break;
      }
      mem_copy(grown, data, len);
      heap_free(data);
      data = grown;
      cap *= 2;
    }
    IoResult r = fd_read(fd, data + len, cap - len);
    if (r.error != 0) {
      rc = r.error;
      break;
    }
    if (r.value == 0)
      break;
    len += r.value;
  }
  fd_close(fd);
  if (rc != 0) {
    heap_free(data);
    return rc;
  }
  *data_out = data;
  *len_out = len;
  return 0;
}

bool file_exists(const char *path) {
  return access_at(AT_FDCWD_VALUE, path, 0) == 0;
}

// --- registry ---------------------------------------------------------------

[[maybe_unused]] constexpr int MAX_OBJECTS = 512;
Object *objects[MAX_OBJECTS];
CRITICAL_SECTION registry_lock;
volatile int32_t registry_lock_state = 0;

void lock() {
  if (registry_lock_state != 2) {
    if (::InterlockedCompareExchange(&registry_lock_state, 1, 0) == 0) {
      ::InitializeCriticalSection(&registry_lock);
      ::InterlockedExchange(&registry_lock_state, 2);
    } else {
      while (registry_lock_state != 2)
        ::Sleep(1);
    }
  }
  ::EnterCriticalSection(&registry_lock);
}
void unlock() { ::LeaveCriticalSection(&registry_lock); }

int alloc_object_fd(Object *obj, int flags, bool readable, bool writable,
                    const char *path) {
  lock();
  int index = -1;
  for (int i = 0; i < MAX_OBJECTS; ++i)
    if (objects[i] == nullptr) {
      objects[i] = obj;
      index = i + 1;
      break;
    }
  unlock();
  if (index < 0) {
    if (obj->destroy != nullptr)
      obj->destroy(obj->payload);
    heap_free(obj);
    return -ENOMEM;
  }
  uintptr_t id = ext_shim::encode(obj->tag, static_cast<uint32_t>(index));
  auto fd_or = fd_alloc_ext(id, flags, readable, writable, path);
  if (!fd_or.has_value()) {
    lock();
    objects[index - 1] = nullptr;
    unlock();
    if (obj->destroy != nullptr)
      obj->destroy(obj->payload);
    heap_free(obj);
    return -fd_or.error();
  }
  return fd_or.value();
}

Object *object_of_id(uintptr_t id) {
  uint32_t index = ext_shim::index_of(id);
  if (index == 0 || index > MAX_OBJECTS)
    return nullptr;
  lock();
  Object *obj = objects[index - 1];
  if (obj != nullptr && obj->tag != ext_shim::tag_of(id))
    obj = nullptr;
  unlock();
  return obj;
}

Object *object_of_fd(int fd, uint32_t tag) {
  auto id_or = fd_ext_id(fd);
  if (!id_or.has_value())
    return nullptr;
  Object *obj = object_of_id(id_or.value());
  if (obj != nullptr && tag != 0 && obj->tag != tag)
    return nullptr;
  return obj;
}

int fd_ready_mask(int fd, int want_mask) {
  // __wince_ext_ready_fd is ext.cpp's readiness engine (files,
  // sockets, legacy EXT, and -- through the shim -- posix2).  It is
  // weak: without ext.cpp linked, only posix2 objects can be
  // answered here and everything else is reported ready, which is
  // the same fallback ext.cpp uses for an unlinked socket layer.
  if (__wince_ext_ready_fd != nullptr)
    return __wince_ext_ready_fd(fd, want_mask);
  Object *obj = object_of_fd(fd, 0);
  if (obj != nullptr && obj->ready != nullptr)
    return obj->ready(obj, want_mask);
  return fd_is_open(fd) ? (want_mask & 3) : 4;
}

bool spawn_thread(DWORD (*fn)(void *), void *arg, size_t stack_size) {
  DWORD tid = 0;
  HANDLE handle = ::CreateThread(nullptr, stack_size, fn, arg, 0, &tid);
  if (handle == nullptr)
    return false;
  ::CloseHandle(handle); // detached: nobody joins helper threads
  return true;
}

HANDLE named_mutex(const char *name) {
  WCHAR wide[128];
  size_t n = 0;
  const char *prefix = "wince-posix2-";
  for (size_t i = 0; prefix[i] != '\0' && n + 1 < 128; ++i)
    wide[n++] = static_cast<WCHAR>(prefix[i]);
  for (size_t i = 0; name[i] != '\0' && n + 1 < 128; ++i) {
    char c = name[i];
    // Mutex names must not contain '\\'; flatten separators.
    if (c == '/' || c == '\\' || c == ':')
      c = '_';
    wide[n++] = static_cast<WCHAR>(c);
  }
  wide[n] = 0;
  return ::CreateMutexW(nullptr, 0, wide);
}

void mutex_lock(HANDLE mutex) {
  if (mutex == nullptr)
    return;
  // Bounded, like the pid registry: a wedged holder must not wedge
  // us forever; proceeding unlocked only risks a torn update.
  ::WaitForSingleObject(mutex, 5000);
}
void mutex_unlock(HANDLE mutex) {
  if (mutex != nullptr)
    ::ReleaseMutex(mutex);
}

} // namespace internal
} // namespace posix2
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

extern "C" {

int64_t __wince_posix2_ext_read(uintptr_t id, void *buf, size_t count,
                                int nonblock, int *error) {
  using namespace LIBC_NAMESPACE::wince::posix2::internal;
  Object *obj = object_of_id(id);
  if (obj == nullptr) {
    *error = EBADF;
    return -1;
  }
  if (obj->read == nullptr) {
    *error = EINVAL;
    return -1;
  }
  return obj->read(obj, buf, count, nonblock, error);
}

int64_t __wince_posix2_ext_write(uintptr_t id, const void *buf, size_t count,
                                 int nonblock, int *error) {
  using namespace LIBC_NAMESPACE::wince::posix2::internal;
  Object *obj = object_of_id(id);
  if (obj == nullptr) {
    *error = EBADF;
    return -1;
  }
  if (obj->write == nullptr) {
    *error = EINVAL;
    return -1;
  }
  return obj->write(obj, buf, count, nonblock, error);
}

int __wince_posix2_ext_close(uintptr_t id) {
  using namespace LIBC_NAMESPACE::wince::posix2::internal;
  uint32_t index = LIBC_NAMESPACE::wince::ext_shim::index_of(id);
  if (index == 0 || index > 512)
    return EBADF;
  lock();
  Object *obj = objects[index - 1];
  if (obj != nullptr &&
      obj->tag == LIBC_NAMESPACE::wince::ext_shim::tag_of(id))
    objects[index - 1] = nullptr;
  else
    obj = nullptr;
  unlock();
  if (obj == nullptr)
    return EBADF;
  if (obj->destroy != nullptr)
    obj->destroy(obj->payload);
  LIBC_NAMESPACE::wince::heap_free(obj);
  return 0;
}

int __wince_posix2_ext_ready(uintptr_t id, int want_mask) {
  using namespace LIBC_NAMESPACE::wince::posix2::internal;
  Object *obj = object_of_id(id);
  if (obj == nullptr)
    return 4;
  if (obj->ready == nullptr)
    return want_mask & 3;
  return obj->ready(obj, want_mask);
}

void __wince_posix2_fd_closed(int fd) {
  // Registrations that reference other fds (kqueue EVFILT_READ on a
  // closed fd, io_uring fixed files) poll readiness, which reports
  // the closed fd as error/hangup; nothing to tear down eagerly.
  (void)fd;
}

} // extern "C"
