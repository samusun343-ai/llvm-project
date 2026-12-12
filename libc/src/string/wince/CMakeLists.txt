# WinCE entrypoints (stage L7, design/libc-migration.md).

add_entrypoint_object(
  _stricmp
  SRCS
    _stricmp.cpp
  HDRS
    ../_stricmp.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.macros.config
)

add_entrypoint_object(
  _strnicmp
  SRCS
    _strnicmp.cpp
  HDRS
    ../_strnicmp.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.macros.config
    libc.hdr.types.size_t
)

add_entrypoint_object(
  _memicmp
  SRCS
    _memicmp.cpp
  HDRS
    ../_memicmp.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.macros.config
    libc.hdr.types.size_t
)

add_entrypoint_object(
  _strdup
  SRCS
    _strdup.cpp
  HDRS
    ../_strdup.h
  DEPENDS
    libc.hdr.errno_macros
    libc.src.__support.common
    libc.src.__support.libc_errno
    libc.src.__support.macros.config
    libc.src.string.allocating_string_utils
)

add_entrypoint_object(
  _strlwr
  SRCS
    _strlwr.cpp
  HDRS
    ../_strlwr.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.macros.config
)

add_entrypoint_object(
  _strupr
  SRCS
    _strupr.cpp
  HDRS
    ../_strupr.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.macros.config
)

add_entrypoint_object(
  _strrev
  SRCS
    _strrev.cpp
  HDRS
    ../_strrev.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.macros.config
)
