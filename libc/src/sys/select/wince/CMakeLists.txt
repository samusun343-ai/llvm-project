# WinCE socket entrypoints (stage L5): thin wrappers over
# src/__support/OSUtil/wince/socket.cpp.

add_entrypoint_object(
  select
  SRCS
    select.cpp
  HDRS
    ../select.h
  DEPENDS
    libc.include.sys_select
    libc.src.__support.OSUtil.wince.socket
    libc.src.__support.OSUtil.wince.socket_impl
    libc.src.__support.common
    libc.src.__support.macros.config
)

add_entrypoint_object(
  pselect
  SRCS
    pselect.cpp
  HDRS
    ../pselect.h
  DEPENDS
    libc.include.sys_select
    libc.src.__support.OSUtil.wince.socket
    libc.src.__support.OSUtil.wince.socket_impl
    libc.src.__support.common
    libc.src.__support.macros.config
)

