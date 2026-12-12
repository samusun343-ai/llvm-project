if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${LIBC_TARGET_OS})
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/${LIBC_TARGET_OS})
endif()

add_entrypoint_object(
  poll
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.poll
)

# ppoll is WinCE-only for now (stage L5), like pselect.
if(${LIBC_TARGET_OS} STREQUAL "wince")
  add_entrypoint_object(
    ppoll
    ALIAS
    DEPENDS
      .wince.ppoll
  )
endif()
