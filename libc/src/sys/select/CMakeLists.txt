if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${LIBC_TARGET_OS})
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/${LIBC_TARGET_OS})
endif()

add_entrypoint_object(
  select
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.select
)

# pselect is WinCE-only for now (stage L5); other OSes have no
# implementation yet, so the alias must not be created for them.
if(${LIBC_TARGET_OS} STREQUAL "wince")
  add_entrypoint_object(
    pselect
    ALIAS
    DEPENDS
      .wince.pselect
  )
endif()
