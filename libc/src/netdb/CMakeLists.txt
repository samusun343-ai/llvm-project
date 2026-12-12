# netdb entrypoints (stage L5, WinCE only for now): the socket
# layer in src/__support/OSUtil/wince/socket.cpp backs these.
if(${LIBC_TARGET_OS} STREQUAL "wince")
  add_subdirectory(wince)
  foreach(netdb_entrypoint getaddrinfo freeaddrinfo gai_strerror getnameinfo gethostbyname gethostbyaddr hstrerror getservbyname getservbyport h_errno)
    add_entrypoint_object(
      ${netdb_entrypoint}
      ALIAS
      DEPENDS
        .wince.${netdb_entrypoint}
    )
  endforeach()
endif()
