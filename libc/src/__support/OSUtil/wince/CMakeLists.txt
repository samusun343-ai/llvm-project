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

add_header_library(
  process
  HDRS
    process.h
  DEPENDS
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
    process.cpp
  HDRS
    api.h
    errno.h
    fd.h
    heap.h
    io.h
    posix.h
    process.h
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
    .process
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

# Stage L6 locale layer: built-in C/en_US/ja_JP rows and the
# locale-object backing, ported from libc-min/src/locale.c.  A
# separate object library like socket_impl above: only the
# locale/langinfo/strftime entrypoints reference it strongly, so
# locale-free programs do not pull the data tables in.
add_header_library(
  locale
  HDRS
    locale.h
  DEPENDS
    libc.hdr.types.locale_t
    libc.include.llvm-libc-types.struct_lconv
    libc.src.__support.macros.config
)

add_object_library(
  locale_impl
  SRCS
    locale.cpp
  HDRS
    locale.h
  DEPENDS
    .api
    .heap
    .locale
    libc.hdr.errno_macros
    libc.hdr.locale_macros
    libc.src.__support.common
    libc.src.__support.libc_errno
    libc.src.__support.macros.config
    libc.src.stdlib.environ_internal
    libc.src.string.memory_utils.inline_memcpy
)

# Stage L6 time zone engine: POSIX TZ strings, tzfile, device zone
# (GetTimeZoneInformation @27) and the locale-aware strftime,
# ported from libc-min/src/time.c.  Separate object for the same
# reason as locale_impl; the time entrypoints reference it.
add_header_library(
  tz
  HDRS
    tz.h
  DEPENDS
    libc.hdr.types.locale_t
    libc.hdr.types.size_t
    libc.hdr.types.struct_tm
    libc.hdr.types.time_t
    libc.src.__support.macros.config
)

add_object_library(
  tz_impl
  SRCS
    tz.cpp
  HDRS
    tz.h
  DEPENDS
    .api
    .fd
    .heap
    .locale
    .tz
    libc.hdr.errno_macros
    libc.hdr.locale_macros
    libc.src.__support.common
    libc.src.__support.libc_errno
    libc.src.__support.macros.config
    libc.src.__support.time.wince.clock_impl
    libc.src.stdlib.environ_internal
    libc.src.time.wince.daylight
    libc.src.time.wince.timezone
    libc.src.time.wince.tzname
    libc.src.string.memory_utils.inline_memcpy
)

# POSIX extension layer: epoll/eventfd/inotify/timerfd/signalfd,
# semaphores, pty/termios, chroot, system/popen/exec, uid/gid,
# uname/rlimit, sigwait, statx birthtime and friends.  Separate
# object like socket_impl: fd.cpp/socket.cpp reach it only
# through weak hooks, so programs that use none of it pull
# neither this object nor ws2.
add_header_library(
  ext
  HDRS
    ext.h
  DEPENDS
    libc.src.__support.macros.config
)

add_object_library(
  ext_impl
  SRCS
    ext.cpp
  HDRS
    ext.h
  DEPENDS
    .api
    .ext
    .fd
    .heap
    .posix
    .process
    .socket
    .socket_impl
    libc.hdr.errno_macros
    libc.src.__support.CPP.string_view
    libc.src.__support.common
    libc.src.__support.libc_errno
    libc.src.__support.macros.config
    libc.src.__support.threads.wince.pthread_impl
    libc.src.__support.time.wince.clock_impl
    libc.src.signal.wince.signal_state
    libc.src.stdlib.environ_internal
    libc.src.string.memory_utils.inline_memcpy
    libc.src.unistd._exit
)
