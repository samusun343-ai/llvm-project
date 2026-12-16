if(${LIBC_TARGET_OS} STREQUAL "wince")
  add_subdirectory(wince)
endif()

add_entrypoint_object(
  times
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.times
)
