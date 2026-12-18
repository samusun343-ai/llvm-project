//===-- WinCE EXT fd hook shim (canonical signatures) -------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The single contract between fd.cpp (FdKind::EXT slots), ext.cpp
// (legacy objects: epoll/eventfd/timerfd/signalfd/inotify/pty) and
// posix2_*.cpp (kqueue/mqueue/fanotify/perf/io_uring/bpf/landlock/
// namespace objects).  Before this header the two sides disagreed:
// fd.cpp declared __wince_ext_read(id, buf, count, &error) while
// ext.cpp defined __wince_ext_read(id, buf, count, nonblock, &error),
// so the error pointer landed in the nonblock slot and *error was
// written through a garbage fifth argument.  The canonical form is
// the five-argument one below; every declarer and definer includes
// this header (or copies it verbatim where a weak declaration must
// stay local) and fd.cpp passes the slot's real nonblock flag.
//
// Id tagging: the fd table stores one uintptr_t.  Bits 24..31 are
// the owner tag, bits 0..23 the owner's object index (1-based).
// Tag 0 is the legacy ext.cpp registry (ids it already handed out
// are < 256, so they decode as tag 0 unchanged).  ext.cpp's hook
// definitions are the shim: tag 0 is served in place, any other tag
// is forwarded to the weak __wince_posix2_ext_* hooks, so a program
// that uses only legacy objects never pulls posix2 in, and vice
// versa the posix2 entrypoints are the only strong references to it.

#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_EXT_SHIM_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_EXT_SHIM_H

#include "src/__support/macros/config.h"

#include <stddef.h>
#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace ext_shim {

enum Tag : uint32_t {
  TAG_LEGACY = 0,   // ext.cpp: epoll/eventfd/timerfd/signalfd/inotify/pty
  TAG_KQUEUE = 1,   // posix2_event.cpp
  TAG_MQUEUE = 2,   // posix2_event.cpp (mqd_t is this fd)
  TAG_FANOTIFY = 3, // posix2_security.cpp
  TAG_PERF = 4,     // posix2_security.cpp
  TAG_IO_URING = 5, // posix2_bpf_uring.cpp (ring fd)
  TAG_BPF = 6,      // posix2_bpf_uring.cpp (prog/map fd)
  TAG_LANDLOCK = 7, // posix2_security.cpp (ruleset fd)
  TAG_NAMESPACE = 8 // posix2_mount_ns.cpp (ns descriptor fd)
};

inline constexpr uintptr_t encode(uint32_t tag, uint32_t index) {
  return (static_cast<uintptr_t>(tag) << 24) |
         static_cast<uintptr_t>(index & 0xffffffu);
}
inline constexpr uint32_t tag_of(uintptr_t id) {
  return static_cast<uint32_t>(id >> 24);
}
inline constexpr uint32_t index_of(uintptr_t id) {
  return static_cast<uint32_t>(id & 0xffffffu);
}

} // namespace ext_shim
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

extern "C" {
// Canonical EXT hooks.  read/write return bytes transferred or -1
// with *error set to an errno value; nonblock is the fd slot's
// O_NONBLOCK state (the object may also remember its create flags).
// close returns 0 or an errno value.  ready_fd returns a mask
// 1=read 2=write 4=error/hangup for the fd (not the raw id).
__attribute__((weak)) int64_t __wince_ext_read(uintptr_t id, void *buf,
                                               size_t count, int nonblock,
                                               int *error);
__attribute__((weak)) int64_t __wince_ext_write(uintptr_t id,
                                                const void *buf,
                                                size_t count, int nonblock,
                                                int *error);
__attribute__((weak)) int __wince_ext_close(uintptr_t id);
__attribute__((weak)) int __wince_ext_ready_fd(int fd, int want_mask);
__attribute__((weak)) void __wince_ext_fd_closed(int fd);

// posix2 side of the shim (defined in posix2_shim.cpp).  Same
// signatures; ext.cpp forwards every non-zero tag here.
__attribute__((weak)) int64_t __wince_posix2_ext_read(uintptr_t id, void *buf,
                                                      size_t count,
                                                      int nonblock,
                                                      int *error);
__attribute__((weak)) int64_t __wince_posix2_ext_write(uintptr_t id,
                                                       const void *buf,
                                                       size_t count,
                                                       int nonblock,
                                                       int *error);
__attribute__((weak)) int __wince_posix2_ext_close(uintptr_t id);
__attribute__((weak)) int __wince_posix2_ext_ready(uintptr_t id,
                                                   int want_mask);
__attribute__((weak)) void __wince_posix2_fd_closed(int fd);
}

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_EXT_SHIM_H
