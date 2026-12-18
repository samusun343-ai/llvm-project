# WinCE entrypoints (POSIX completion surface, posix2.h).

add_entrypoint_object(
  perf_event_open
  SRCS
    perf_event_open.cpp
  HDRS
    ../perf_event_open.h
  DEPENDS
    libc.hdr.errno_macros
    libc.src.__support.OSUtil.osutil
    libc.src.__support.OSUtil.wince.ext
    libc.src.__support.OSUtil.wince.ext_impl
    libc.src.__support.OSUtil.wince.fd
    libc.src.__support.OSUtil.wince.posix
    libc.src.__support.OSUtil.wince.posix2
    libc.src.__support.OSUtil.wince.posix2_impl
    libc.src.__support.OSUtil.wince.process
    libc.src.__support.common
    libc.src.__support.libc_errno
    libc.src.__support.macros.config
)
