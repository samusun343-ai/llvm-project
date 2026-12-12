# WinCE entrypoints (stage L7, design/libc-migration.md).

add_entrypoint_object(
  getrandom
  SRCS
    getrandom.cpp
  HDRS
    ../getrandom.h
  DEPENDS
    libc.hdr.errno_macros
    libc.src.__support.common
    libc.src.__support.libc_errno
    libc.src.__support.macros.config
    libc.hdr.types.size_t
    libc.hdr.types.ssize_t
    libc.src.__support.OSUtil.wince.posix
    libc.src.__support.OSUtil.osutil
)
