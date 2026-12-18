if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${LIBC_TARGET_OS})
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/${LIBC_TARGET_OS})
endif()

add_entrypoint_object(
  aio_read
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.aio_read
)

add_entrypoint_object(
  aio_write
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.aio_write
)

add_entrypoint_object(
  aio_fsync
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.aio_fsync
)

add_entrypoint_object(
  aio_error
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.aio_error
)

add_entrypoint_object(
  aio_return
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.aio_return
)

add_entrypoint_object(
  aio_cancel
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.aio_cancel
)

add_entrypoint_object(
  aio_suspend
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.aio_suspend
)

add_entrypoint_object(
  lio_listio
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.lio_listio
)
