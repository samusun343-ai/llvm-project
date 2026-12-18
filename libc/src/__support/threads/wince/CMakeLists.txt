# WinCE thread layer (stage L4): the libc-min pthread implementation
# ported into the OS layer, plus the platform Mutex that
# LIBC_THREAD_MODE_PLATFORM selects for File/stdio/atexit locking.

add_header_library(
  mutex
  HDRS
    mutex.h
  DEPENDS
    libc.src.__support.OSUtil.wince.api
    libc.src.__support.macros.attributes
    libc.src.__support.macros.config
    libc.src.__support.threads.mutex_common
)

add_header_library(
  pthread_impl_header
  HDRS
    pthread_impl.h
  DEPENDS
    libc.include.pthread
    libc.include.sched
    libc.src.__support.macros.config
)

add_object_library(
  pthread_impl
  SRCS
    pthread_impl.cpp
  HDRS
    pthread_impl.h
  DEPENDS
    .pthread_impl_header
    libc.hdr.errno_macros
    libc.hdr.pthread_macros
    libc.hdr.sched_macros
    libc.hdr.time_macros
    libc.src.__support.OSUtil.wince.api
    libc.src.__support.OSUtil.wince.contracts
    libc.src.__support.OSUtil.wince.heap
    libc.src.__support.libc_errno
    libc.src.__support.macros.config
    libc.src.__support.time.wince.clock_gettime
    libc.src.errno.errno
)
