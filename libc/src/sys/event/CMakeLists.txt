if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${LIBC_TARGET_OS})
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/${LIBC_TARGET_OS})
endif()

add_entrypoint_object(
  kqueue
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.kqueue
)

add_entrypoint_object(
  kevent
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.kevent
)
