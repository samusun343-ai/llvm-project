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

# Stage L5 socket layer: a separate object library, deliberately
# NOT part of wince_util above.  The fd table/startup reach it
# only through weak hooks and the socket entrypoints are the only
# strong references, so socket-free programs pull neither this
# object nor a ws2.dll import.
add_header_library(
  socket
  HDRS
    socket.h
  DEPENDS
    libc.hdr.types.fd_set
    libc.hdr.types.nfds_t
    libc.hdr.types.sigset_t
    libc.hdr.types.socklen_t
    libc.hdr.types.ssize_t
    libc.hdr.types.struct_addrinfo
    libc.hdr.types.struct_hostent
    libc.hdr.types.struct_msghdr
    libc.hdr.types.struct_pollfd
    libc.hdr.types.struct_servent
    libc.hdr.types.struct_sockaddr
    libc.hdr.types.struct_timespec
    libc.hdr.types.struct_timeval
    libc.src.__support.macros.config
)

add_object_library(
  socket_impl
  SRCS
    socket.cpp
  HDRS
    socket.h
  DEPENDS
    .api
    .fd
    .heap
    .socket
    libc.hdr.errno_macros
    libc.hdr.inet_address_macros
    libc.hdr.netdb_macros
    libc.hdr.netinet_in_macros
    libc.hdr.poll_macros
    libc.hdr.sys_select_macros
    libc.hdr.sys_socket_macros
    libc.hdr.types.struct_in6_addr
    libc.hdr.types.struct_in_addr
    libc.hdr.types.struct_iovec
    libc.hdr.types.struct_linger
    libc.hdr.types.struct_sockaddr_in
    libc.hdr.types.struct_sockaddr_in6
    libc.src.__support.CPP.span
    libc.src.__support.common
    libc.src.__support.libc_errno
    libc.src.__support.macros.config
    libc.src.__support.net.address
    libc.src.string.memory_utils.inline_memcpy
)
