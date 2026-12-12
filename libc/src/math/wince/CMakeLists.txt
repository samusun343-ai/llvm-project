# WinCE entrypoints (stage L7, design/libc-migration.md).

add_entrypoint_object(
  _finite
  SRCS
    _finite.cpp
  HDRS
    ../_finite.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.macros.config
)

add_entrypoint_object(
  _isnan
  SRCS
    _isnan.cpp
  HDRS
    ../_isnan.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.macros.config
)

add_entrypoint_object(
  _fpclass
  SRCS
    _fpclass.cpp
  HDRS
    ../_fpclass.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.macros.config
)

add_entrypoint_object(
  _hypot
  SRCS
    _hypot.cpp
  HDRS
    ../_hypot.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.macros.config
    libc.src.math.hypot
)

add_entrypoint_object(
  _copysign
  SRCS
    _copysign.cpp
  HDRS
    ../_copysign.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.macros.config
    libc.src.math.copysign
)

add_entrypoint_object(
  _logb
  SRCS
    _logb.cpp
  HDRS
    ../_logb.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.macros.config
    libc.src.math.logb
)

add_entrypoint_object(
  _nextafter
  SRCS
    _nextafter.cpp
  HDRS
    ../_nextafter.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.macros.config
    libc.src.math.nextafter
)

add_entrypoint_object(
  _chgsign
  SRCS
    _chgsign.cpp
  HDRS
    ../_chgsign.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.macros.config
)

add_entrypoint_object(
  _scalb
  SRCS
    _scalb.cpp
  HDRS
    ../_scalb.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.macros.config
    libc.src.math.scalbn
)
