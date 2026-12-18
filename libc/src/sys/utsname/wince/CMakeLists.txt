# WinCE entrypoints (POSIX extension surface).

add_entrypoint_object(
  uname
  SRCS
    uname.cpp
  HDRS
    ../uname.h
  DEPENDS
    libc.hdr.errno_macros
    libc.hdr.types.struct_utsname
    libc.src.__support.OSUtil.osutil
    libc.src.__support.OSUtil.wince.ext
    libc.src.__support.OSUtil.wince.ext_impl
    libc.src.__support.OSUtil.wince.fd
    libc.src.__support.OSUtil.wince.posix
    libc.src.__support.OSUtil.wince.process
    libc.src.__support.common
    libc.src.__support.libc_errno
    libc.src.__support.macros.config
)
