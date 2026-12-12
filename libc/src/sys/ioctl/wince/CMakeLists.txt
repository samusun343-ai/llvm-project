add_entrypoint_object(
  ioctl
  SRCS
    ioctl.cpp
  HDRS
    ../ioctl.h
  DEPENDS
    libc.hdr.errno_macros
    libc.src.__support.OSUtil.osutil
    libc.src.__support.OSUtil.wince.fd
    libc.src.__support.OSUtil.wince.posix
    libc.src.__support.common
    libc.src.__support.libc_errno
    libc.src.__support.macros.config
)

