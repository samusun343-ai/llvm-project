# WinCE sched entrypoints (stage L4): Sleep(0) yield and the
# single SCHED_OTHER priority level, over pthread_impl.cpp.

add_entrypoint_object(
  sched_yield
  SRCS
    sched_yield.cpp
  HDRS
    ../sched_yield.h
  DEPENDS
    libc.include.sched
    libc.src.__support.common
    libc.src.__support.macros.config
    libc.src.__support.threads.wince.pthread_impl
)

add_entrypoint_object(
  sched_get_priority_max
  SRCS
    sched_get_priority_max.cpp
  HDRS
    ../sched_get_priority_max.h
  DEPENDS
    libc.include.sched
    libc.src.__support.common
    libc.src.__support.macros.config
    libc.src.__support.threads.wince.pthread_impl
)

add_entrypoint_object(
  sched_get_priority_min
  SRCS
    sched_get_priority_min.cpp
  HDRS
    ../sched_get_priority_min.h
  DEPENDS
    libc.include.sched
    libc.src.__support.common
    libc.src.__support.macros.config
    libc.src.__support.threads.wince.pthread_impl
)

