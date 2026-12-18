if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${LIBC_TARGET_OS})
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/${LIBC_TARGET_OS})
endif()

add_entrypoint_object(
  seccomp
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.seccomp
)

add_entrypoint_object(
  landlock_create_ruleset
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.landlock_create_ruleset
)

add_entrypoint_object(
  landlock_add_rule
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.landlock_add_rule
)

add_entrypoint_object(
  landlock_restrict_self
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.landlock_restrict_self
)
