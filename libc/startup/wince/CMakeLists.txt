# WinCE startup: crt0 stays outside libc (wince-sysroot/crt); this
# directory provides the libc side of the crt0 contract
# (__wince_libc_init/fini/reset_after_fini).  There is no crt1.o:
# the entry points are mainCRTStartup/WinMainCRTStartup/
# DllMainCRTStartup from the crt archive.

add_entrypoint_object(
  init
  SRCS
    init.cpp
  DEPENDS
    libc.hdr.types.FILE
    libc.src.__support.File.file
    libc.src.__support.OSUtil.osutil
    libc.src.__support.OSUtil.wince.fd
    libc.src.__support.macros.config
    libc.src.errno.errno
    libc.src.stdlib.atexit
)

# lib/CMakeLists.txt expects a libc-startup target in fullbuild
# mode (baremetal is the only exemption).  Nothing to install: the
# init object is part of libc.a via entrypoints.txt.
add_custom_target(libc-startup)
add_dependencies(libc-startup libc.startup.wince.init)
