if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${LIBC_TARGET_OS})
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/${LIBC_TARGET_OS})
endif()

add_entrypoint_object(
  io_uring_setup
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.io_uring_setup
)

add_entrypoint_object(
  io_uring_enter
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.io_uring_enter
)

add_entrypoint_object(
  io_uring_register
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.io_uring_register
)
