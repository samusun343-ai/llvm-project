# WinCE socket entrypoints (stage L5): thin wrappers over
# src/__support/OSUtil/wince/socket.cpp.

add_entrypoint_object(
  poll
  SRCS
    poll.cpp
  HDRS
    ../poll.h
  DEPENDS
    libc.include.poll
    libc.src.__support.OSUtil.wince.socket
    libc.src.__support.OSUtil.wince.socket_impl
    libc.src.__support.common
    libc.src.__support.macros.config
)

add_entrypoint_object(
  ppoll
  SRCS
    ppoll.cpp
  HDRS
    ../ppoll.h
  DEPENDS
    libc.include.poll
    libc.src.__support.OSUtil.wince.socket
    libc.src.__support.OSUtil.wince.socket_impl
    libc.src.__support.common
    libc.src.__support.macros.config
)

