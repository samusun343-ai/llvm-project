//===--- Implementation of the WinCE specialization of File ------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "src/__support/File/wince/file.h"

#include "hdr/errno_macros.h"
#include "hdr/stdio_macros.h"
#include "hdr/types/off_t.h"
#include "src/__support/CPP/new.h"
#include "src/__support/File/file.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/alloc-checker.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

FileIOResult wince_file_write(File *f, const void *data, size_t size) {
  auto *wf = reinterpret_cast<WinceFile *>(f);
  wince::IoResult result = wince::fd_write(wf->get_fd(), data, size);
  if (result.error != 0)
    return {0, result.error};
  return result.value;
}

FileIOResult wince_file_read(File *f, void *buf, size_t size) {
  auto *wf = reinterpret_cast<WinceFile *>(f);
  wince::IoResult result = wince::fd_read(wf->get_fd(), buf, size);
  if (result.error != 0)
    return {0, result.error};
  return result.value;
}

ErrorOr<off_t> wince_file_seek(File *f, off_t offset, int whence) {
  auto *wf = reinterpret_cast<WinceFile *>(f);
  auto result = wince::fd_seek(wf->get_fd(), offset, whence);
  if (!result.has_value())
    return Error(result.error());
  return static_cast<off_t>(result.value());
}

int wince_file_close(File *f) {
  File::remove_file(f);
  auto *wf = reinterpret_cast<WinceFile *>(f);
  int rc = 0;
  if (wf->should_close_fd())
    rc = wince::fd_close(wf->get_fd());
  delete wf;
  return rc;
}

namespace {

struct ModeDecode {
  wince::OpenAccess access;
  wince::OpenDisposition disposition;
  bool append;
};

bool decode_mode(File::ModeFlags modeflags, ModeDecode &out) {
  using OpenMode = File::OpenMode;
  bool plus = (modeflags & static_cast<File::ModeFlags>(OpenMode::PLUS)) != 0;
  bool append =
      (modeflags & static_cast<File::ModeFlags>(OpenMode::APPEND)) != 0;
  bool write =
      (modeflags & static_cast<File::ModeFlags>(OpenMode::WRITE)) != 0;
  bool exclusive =
      (modeflags & static_cast<File::ModeFlags>(File::CreateType::EXCLUSIVE)) !=
      0;
  out.append = append;
  out.access = plus    ? wince::OpenAccess::RDWR
               : write || append ? wince::OpenAccess::WRITE
                                 : wince::OpenAccess::READ;
  if (exclusive)
    out.disposition = wince::OpenDisposition::CREATE_EXCLUSIVE;
  else if (append)
    out.disposition = wince::OpenDisposition::CREATE_APPEND;
  else if (write)
    out.disposition = wince::OpenDisposition::CREATE_TRUNCATE;
  else
    out.disposition = wince::OpenDisposition::EXISTING;
  return true;
}

ErrorOr<WinceFile *> make_file(int fd, File::ModeFlags modeflags) {
  uint8_t *buffer;
  {
    AllocChecker ac;
    buffer = new (ac) uint8_t[File::DEFAULT_BUFFER_SIZE];
    if (!ac)
      return Error(ENOMEM);
  }
  AllocChecker ac;
  auto *file = new (ac) WinceFile(fd, buffer, File::DEFAULT_BUFFER_SIZE,
                                  _IOFBF, true, modeflags);
  if (!ac) {
    delete[] buffer;
    return Error(ENOMEM);
  }
  File::add_file(file);
  return file;
}

} // namespace

ErrorOr<File *> openfile(const char *path, const char *mode) {
  File::ModeFlags modeflags = File::mode_flags(mode);
  if (modeflags == 0)
    return Error(EINVAL);
  ModeDecode decoded;
  decode_mode(modeflags, decoded);
  auto fd = wince::fd_open(path, decoded.access, decoded.disposition,
                           decoded.append);
  if (!fd.has_value())
    return Error(fd.error());
  auto file = make_file(fd.value(), modeflags);
  if (!file.has_value()) {
    wince::fd_close(fd.value());
    return Error(file.error());
  }
  return static_cast<File *>(file.value());
}

ErrorOr<WinceFile *> create_file_from_fd(int fd, const char *mode) {
  File::ModeFlags modeflags = File::mode_flags(mode);
  if (modeflags == 0)
    return Error(EINVAL);
  if (!wince::fd_is_open(fd))
    return Error(EBADF);
  using OpenMode = File::OpenMode;
  bool want_read =
      (modeflags & static_cast<File::ModeFlags>(OpenMode::READ)) != 0 ||
      (modeflags & static_cast<File::ModeFlags>(OpenMode::PLUS)) != 0;
  bool want_write =
      (modeflags & static_cast<File::ModeFlags>(OpenMode::WRITE)) != 0 ||
      (modeflags & static_cast<File::ModeFlags>(OpenMode::APPEND)) != 0 ||
      (modeflags & static_cast<File::ModeFlags>(OpenMode::PLUS)) != 0;
  if ((want_read && !wince::fd_readable(fd)) ||
      (want_write && !wince::fd_writable(fd)))
    return Error(EINVAL);
  bool append =
      (modeflags & static_cast<File::ModeFlags>(OpenMode::APPEND)) != 0;
  if (append) {
    // POSIX fdopen: "a" positions the stream at end-of-file and
    // writes append.  The fd itself may have been opened without
    // O_APPEND, so set the description flag (fd_write then seeks
    // to the end on every write) and move to the end now, which
    // is also the initial read position for "a+".
    auto flags = wince::fd_flags(fd);
    if (flags.has_value())
      wince::fd_setfl(fd, flags.value() | wince::O_APPEND_V);
    if (wince::fd_kind(fd) == wince::FdKind::FILE)
      wince::fd_seek(fd, 0, 2 /* SEEK_END */);
  }
  return make_file(fd, modeflags);
}

ErrorOr<File *> reopen_file(File *f, const char *path, const char *mode) {
  File::ModeFlags modeflags = File::mode_flags(mode);
  if (modeflags == 0)
    return Error(EINVAL);
  ModeDecode decoded;
  decode_mode(modeflags, decoded);
  auto *wf = reinterpret_cast<WinceFile *>(f);
  f->flush();
  auto fd = wince::fd_open(path, decoded.access, decoded.disposition,
                           decoded.append);
  if (wf->should_close_fd() && wf->get_fd() >= 0)
    wince::fd_close(wf->get_fd());
  if (!fd.has_value()) {
    wf->set_fd(-1, false);
    f->reopen_reset(modeflags);
    return Error(fd.error());
  }
  wf->set_fd(fd.value(), true);
  f->reopen_reset(modeflags);
  return f;
}

int get_fileno(File *f) {
  auto *wf = reinterpret_cast<WinceFile *>(f);
  return wf->get_fd();
}

} // namespace LIBC_NAMESPACE_DECL
