# Stage L6: on WinCE the entrypoints below delegate to the built-in
# locale layer (OSUtil/wince/locale.cpp); other targets keep the
# C-only implementations in this directory.
set(wince_locale_deps)
if(LIBC_TARGET_OS_IS_WINCE)
  set(wince_locale_deps libc.src.__support.OSUtil.wince.locale_impl)
endif()

add_object_library(
  locale
  SRCS
    locale.cpp
  HDRS
    locale.h
  DEPENDS
    libc.hdr.types.locale_t
)

add_entrypoint_object(
  localeconv
  SRCS
    localeconv.cpp
  HDRS
    localeconv.h
  DEPENDS
    libc.include.locale
    ${wince_locale_deps}
  CXX_STANDARD
    20 # For designated initializers
)

add_entrypoint_object(
  newlocale
  SRCS
    newlocale.cpp
  HDRS
    newlocale.h
  DEPENDS
    libc.hdr.locale_macros
    libc.hdr.types.locale_t
    .locale
    ${wince_locale_deps}
)

add_entrypoint_object(
  duplocale
  SRCS
    duplocale.cpp
  HDRS
    duplocale.h
  DEPENDS
    libc.hdr.types.locale_t
    ${wince_locale_deps}
)

add_entrypoint_object(
  setlocale
  SRCS
    setlocale.cpp
  HDRS
    setlocale.h
  DEPENDS
    libc.hdr.locale_macros
    libc.hdr.types.locale_t
    ${wince_locale_deps}
)

add_entrypoint_object(
  uselocale
  SRCS
    uselocale.cpp
  HDRS
    uselocale.h
  DEPENDS
    libc.hdr.locale_macros
    libc.hdr.types.locale_t
    .locale
    ${wince_locale_deps}
)

add_entrypoint_object(
  freelocale
  SRCS
    freelocale.cpp
  HDRS
    freelocale.h
  DEPENDS
    libc.hdr.types.locale_t
    ${wince_locale_deps}
)
