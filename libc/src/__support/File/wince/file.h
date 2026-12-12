//===--- WinCE specialization of the File data structure --------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC___SUPPORT_FILE_WINCE_FILE_H
#define LLVM_LIBC_SRC___SUPPORT_FILE_WINCE_FILE_H

#include "hdr/types/off_t.h"
#include "src/__support/File/file.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

FileIOResult wince_file_write(File *, const void *, size_t);
FileIOResult wince_file_read(File *, void *, size_t);
ErrorOr<off_t> wince_file_seek(File *, off_t, int);
int wince_file_close(File *);

// A File backed by an fd in the WinCE fd table
// (src/__support/OSUtil/wince/fd.h).  The fd is owned by the File
// unless constructed for a std stream (owned=false at the File
// level; the fd itself is still closed by wince_file_close only
// when close_fd is set).
class WinceFile : public File {
  int fd;
  bool close_fd;
  // Path to remove when the file is closed (tmpfile); owned,
  // allocated with new char[].  Nullptr for ordinary files.
  char *delete_on_close_path = nullptr;

public:
  constexpr WinceFile(int file_descriptor, uint8_t *buffer,
                      size_t buffer_size, int buffer_mode, bool owned,
                      File::ModeFlags modeflags, bool close_on_close = true)
      : File(&wince_file_write, &wince_file_read, &wince_file_seek,
             &wince_file_close, buffer, buffer_size, buffer_mode, owned,
             modeflags),
        fd(file_descriptor), close_fd(close_on_close) {}

  int get_fd() const { return fd; }
  bool should_close_fd() const { return close_fd; }
  void set_fd(int new_fd, bool close_on_close) {
    fd = new_fd;
    close_fd = close_on_close;
  }
  char *get_delete_on_close_path() const { return delete_on_close_path; }
  void set_delete_on_close_path(char *path) { delete_on_close_path = path; }
};

// Reopen an existing File on a new path/mode (freopen).  On
// failure the stream is left with no backing fd.
ErrorOr<File *> reopen_file(File *f, const char *path, const char *mode);
// Mark a File so its path is removed when it is closed (tmpfile,
// where the name cannot be unlinked while the file is open).
int set_delete_on_close(File *f, const char *path);

// Create a File object and associate it with an existing fd
// (fdopen).  The fd is adopted: closing the File closes the fd.
ErrorOr<WinceFile *> create_file_from_fd(int fd, const char *mode);

} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_FILE_WINCE_FILE_H
