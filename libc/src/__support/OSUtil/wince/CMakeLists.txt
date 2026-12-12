# WinCE OS layer: fd table/cwd/path resolution, heap backing, errno
# translation, exit and stderr IO over coredll.  The generic
# OSUtil/CMakeLists.txt picks this directory up by OS name and
# aliases wince_util as libc.src.__support.OSUtil.osutil.

add_header_library(
  api
  HDRS
    api.h
  DEPENDS
    libc.src.__support.macros.config
)

add_header_library(
  errno
  HDRS
    errno.h
  DEPENDS
    .api
    libc.src.__support.macros.config
)

add_header_library(
  heap
  HDRS
    heap.h
  DEPENDS
    libc.src.__support.macros.config
)

add_header_library(
  fd
  HDRS
    fd.h
  DEPENDS
    .api
    libc.src.__support.error_or
    libc.src.__support.macros.config
)

add_header_library(
  posix
  HDRS
    posix.h
  DEPENDS
    .api
    libc.src.__support.error_or
    libc.src.__support.macros.config
)

add_object_library(
  wince_util
  SRCS
    errno.cpp
    exit.cpp
    fd.cpp
    heap.cpp
    io.cpp
    posix.cpp
  HDRS
    api.h
    errno.h
    fd.h
    heap.h
    io.h
    posix.h
  DEPENDS
    libc.hdr.errno_macros
    libc.src.__support.CPP.string_view
    libc.src.__support.common
    libc.src.__support.error_or
    libc.src.__support.macros.config
    libc.src.__support.time.wince.clock_impl
    libc.src.string.memory_utils.inline_memcpy
)
