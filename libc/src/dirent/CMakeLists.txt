if(${LIBC_TARGET_OS} STREQUAL "wince")
  add_subdirectory(wince)
  foreach(dirent_entrypoint opendir fdopendir readdir closedir rewinddir
                            dirfd)
    add_entrypoint_object(
      ${dirent_entrypoint}
      ALIAS
      DEPENDS
        .wince.${dirent_entrypoint}
    )
  endforeach()
else()
  add_entrypoint_object(
    opendir
    SRCS
      opendir.cpp
    HDRS
      opendir.h
    DEPENDS
      libc.include.dirent
      libc.src.__support.File.dir
      libc.src.__support.File.platform_dir
      libc.src.errno.errno
  )

  add_entrypoint_object(
    dirfd
    SRCS
      dirfd.cpp
    HDRS
      dirfd.h
    DEPENDS
      libc.include.dirent
      libc.src.__support.File.dir
      libc.src.__support.File.platform_dir
  )

  add_entrypoint_object(
    closedir
    SRCS
      closedir.cpp
    HDRS
      closedir.h
    DEPENDS
      libc.include.dirent
      libc.src.__support.File.dir
      libc.src.__support.File.platform_dir
      libc.src.errno.errno
  )

  add_entrypoint_object(
    readdir
    SRCS
      readdir.cpp
    HDRS
      readdir.h
    DEPENDS
      libc.include.dirent
      libc.src.__support.File.dir
      libc.src.__support.File.platform_dir
      libc.src.errno.errno
  )

  add_entrypoint_object(
    fdopendir
    SRCS
      fdopendir.cpp
    HDRS
      fdopendir.h
    DEPENDS
      libc.src.__support.common
      libc.src.__support.macros.config
      libc.hdr.types.DIR
      libc.src.__support.File.dir
      libc.src.errno.errno
  )

endif()

add_entrypoint_object(
  seekdir
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.seekdir
)

add_entrypoint_object(
  telldir
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.telldir
)

add_entrypoint_object(
  scandir
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.scandir
)

add_entrypoint_object(
  alphasort
  ALIAS
  DEPENDS
    .${LIBC_TARGET_OS}.alphasort
)
