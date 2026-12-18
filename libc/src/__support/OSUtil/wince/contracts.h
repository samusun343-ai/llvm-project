//===-- WinCE sysroot base contracts (std::os::wince) ------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The single declaration point for the __wince_* base contracts
// that Rust std (std::os::wince and the wince branches of
// sys::fs/sys::process) references directly.  The mapping between
// these names/shapes and the OS layer's internal implementations
// (complete.cpp sink/console/identity, fd.cpp open, posix.cpp
// stat_ext, process.cpp spawn extension) is recorded in
// CONTRACTS.md at the root of the merged overlay; this header is
// the C ABI both sides compile against.
//
// Conventions (rust CHANGES.md): C ABI; paths are NUL-terminated
// UTF-8, names/titles/command lines UTF-16.  Fallible functions
// return 0 / a handle / an fd on success and -1 / nullptr /
// INVALID_SOCKET with errno set on failure, except the
// spawn-attribute setters, which return an errno value directly,
// and the pure translators/predicates noted per function.  Unknown
// or unhonorable flag bits are an error, never silently dropped.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_CONTRACTS_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_CONTRACTS_H

#include "src/__support/macros/config.h"

#include <stddef.h>
#include <stdint.h>

extern "C" {

// --- handles / stdio / errors (complete.cpp, fd.cpp, errno.cpp) ---
void *__wince_fd_to_handle(int fd);
void *__wince_fd_detach_handle(int fd);
int __wince_handle_to_fd(void *handle);
uint32_t __wince_fd_to_socket(int fd);
uint32_t __wince_fd_detach_socket(int fd);
int __wince_socket_to_fd(uint32_t socket);
void *__wince_pid_to_handle(int32_t pid);
void *__wince_pid_detach_handle(int32_t pid);
void *__wince_pthread_to_handle(void *thread);
void *__wince_pthread_detach_handle(void *thread);
// New owned duplicate, same access; nullptr + errno on failure.
void *__wince_duplicate_handle(void *handle);
// Borrowed native handle behind std slot 0/1/2; nullptr when the
// slot is synthetic (null/debug/console/pipe/socket/ext).
void *__wince_std_handle(int which);
// Replace std slot with a duplicate of `handle` (caller keeps the
// original); nullptr detaches to the null device.  0 or -1+errno,
// slot unchanged on failure.
int __wince_set_std_handle(int which, void *handle);
// Pure native-code (GetLastError or Winsock) -> errno; 0 when
// there is no honest mapping.
int __wince_native_error_to_errno(uint32_t code);
// The same tables under their OS-layer names (errno.cpp).
int __wince_errno_from_win32(uint32_t code);
int __wince_errno_from_last_error(void);
int __wince_errno_from_wsa(int wsa);
// Calling thread's Winsock error (socket.cpp; referencing it
// pulls the socket layer, as does __wince_ws2_closesocket).
int __wince_ws2_get_last_error(void);
int __wince_child_native_exit_code(int32_t pid, uint32_t *code);

// --- filesystem (fd.cpp, posix.cpp, complete.cpp) ---
int __wince_open(const char *path, int flags, int mode, int share_mode,
                 uint32_t attributes);
struct __wince_open_ex_options {
  int32_t share_mode;
  uint32_t attributes;
  uint32_t access_mode;
  uint32_t custom_flags;
  uint32_t security_qos_flags;
  uint32_t present; // 1 share, 2 attrs, 4 access, 8 custom, 16 qos
};
int __wince_open_ex(const char *path, int flags, int mode,
                    const struct __wince_open_ex_options *options);
// Native metadata captured with a stat result.  `reserved` carries
// the __wince_stat_ext kind (0 file, 1 dir, 2 fifo, 3 unix socket,
// 4 symlink, 5 hard link, 6 socket fd, 7 pipe fd, 8 synthetic).
struct __wince_native_file_attr {
  uint32_t attributes;
  uint32_t reserved;
  uint64_t creation_ticks; // FILETIME, 0 = not recorded
  uint64_t access_ticks;
  uint64_t write_ticks;
  uint64_t file_size;
};
// `stat` is the public struct stat layout (hdr/types/struct_stat.h);
// passed as void* here so this header stays free of hdr types.
int __wince_stat_ex(const char *path, int follow, void *stat,
                    struct __wince_native_file_attr *native);
int __wince_fstat_ex(int fd, void *stat,
                     struct __wince_native_file_attr *native);
// OS-layer form of the same query (posix.cpp): errno value return,
// fd>=0 or path addressing, wider native struct.
struct __wince_stat_ext_result {
  uint32_t attributes;
  uint32_t volume_serial;
  uint64_t creation_filetime;
  uint64_t access_filetime;
  uint64_t write_filetime;
  uint64_t file_index;
  uint64_t size;
  uint32_t number_of_links;
  uint32_t kind;
};
int __wince_stat_ext(int fd, const char *path,
                     struct __wince_stat_ext_result *out);
// Rust shape: by path / by fd.  The OS-layer fd-or-path form is
// __wince_set_file_attributes_ex (complete.h); the two-argument
// name belongs to this contract (see CONTRACTS.md).
int __wince_set_file_attributes(const char *path, uint32_t attributes);
int __wince_fset_file_attributes(int fd, uint32_t attributes);
int64_t __wince_seek_read(int fd, void *buf, size_t len, uint64_t offset);
int64_t __wince_seek_write(int fd, const void *buf, size_t len,
                           uint64_t offset);
int __wince_symlink(const char *original, const char *link, int is_dir);
int __wince_chroot(const char *dir);
int __wince_mkfifo(const char *path, uint32_t mode);

// --- process (process.cpp, complete.cpp) ---
// Spawn-attribute setters return an errno value directly.
int __wince_posix_spawnattr_set_creation_flags(void *attr, uint32_t flags);
int __wince_posix_spawnattr_set_show_window(void *attr, uint16_t cmd_show);
int __wince_posix_spawnattr_set_desktop(void *attr, const char *desktop);
int __wince_posix_spawnattr_set_chroot(void *attr, const char *dir);
int __wince_posix_spawnattr_set_arg_quoting(void *attr,
                                            const uint8_t *modes,
                                            size_t len);
// Single-user virtual identity: writes uid/gid and up to
// `capacity` supplementary groups, returns the group count or
// -1+errno.
int __wince_current_identity(uint32_t *uid, uint32_t *gid, uint32_t *groups,
                             size_t capacity);
// Copy cmdline with the spawn descriptor trailer removed,
// NUL-terminated; returns length incl. NUL.  Null/too-small out
// writes nothing and returns the required capacity.
size_t __wince_strip_descriptor_tokens(const uint16_t *cmdline,
                                       uint16_t *out, size_t capacity);
// This process's full command line, NUL-terminated: the quoted
// module path (argv[0], as crt0/env::args report it) followed by
// the native GetCommandLineW arguments with the spawn descriptor
// trailer removed.  CE's native string carries the arguments
// only, so it is empty for a no-argument process; this contract
// never is.  Two-call like above; returns 0 -- distinct from any
// required length -- when the command line cannot be obtained
// (GetCommandLineW null, or the module path unavailable), so a
// caller must not present an empty string as the command line.
size_t __wince_current_command_line(uint16_t *out, size_t capacity);

// --- named synchronization objects (complete.cpp) ---
void *__wince_create_mutex(const uint16_t *name, int initial_owner,
                           int *already_exists);
void *__wince_open_mutex(const uint16_t *name);
void *__wince_create_event(const uint16_t *name, int manual_reset,
                           int initial_state, int *already_exists);
void *__wince_open_event(const uint16_t *name);
void *__wince_create_semaphore(const uint16_t *name, int initial_count,
                               int maximum_count, int *already_exists);
void *__wince_open_semaphore(const uint16_t *name);
// 0 signaled/acquired, 1 timeout, 2 abandoned mutex, -1+errno.
int __wince_wait_for_single_object(void *handle, uint32_t timeout_ms);
int __wince_release_mutex(void *handle);
int __wince_set_event(void *handle);
int __wince_reset_event(void *handle);
int __wince_pulse_event(void *handle);
int __wince_release_semaphore(void *handle, int release_count,
                              int *previous_count);

// --- virtual console (complete.cpp) ---
int __wince_console_attach(void);
int __wince_console_detach(void);
int __wince_console_is_attached(void); // predicate 1/0
int __wince_console_size(uint16_t *columns, uint16_t *rows);
int __wince_console_set_size(uint16_t columns, uint16_t rows);
// Two-call: null buf returns required length incl. NUL.
int __wince_console_title(uint16_t *buf, size_t capacity);
int __wince_console_set_title(const uint16_t *title);
int __wince_console_mode(int which, uint32_t *mode);
int __wince_console_set_mode(int which, uint32_t mode);
// Borrowed native handle behind a console stream.  The virtual
// console has no kernel object, so this is always nullptr (see
// CONTRACTS.md); it exists so the ABI is complete and honest.
void *__wince_console_handle(int which);
// 1 iff fd is a terminal (virtual-console or pty backed); the
// same predicate isatty reports.
int __wince_fd_is_terminal(int fd);

} // extern "C"

#endif // LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_CONTRACTS_H
