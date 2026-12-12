# Stage L6: nl_langinfo over the WinCE built-in locales
# (OSUtil/wince/locale.cpp).  Other targets get the empty-string
# stub in the same sources until locale data lands there.
set(wince_locale_deps)
if(LIBC_TARGET_OS_IS_WINCE)
  set(wince_locale_deps libc.src.__support.OSUtil.wince.locale_impl)
endif()

add_entrypoint_object(
  nl_langinfo
  SRCS
    nl_langinfo.cpp
  HDRS
    nl_langinfo.h
  DEPENDS
    libc.hdr.types.nl_item
    libc.src.__support.common
    libc.src.__support.macros.config
    ${wince_locale_deps}
)

add_entrypoint_object(
  nl_langinfo_l
  SRCS
    nl_langinfo_l.cpp
  HDRS
    nl_langinfo_l.h
  DEPENDS
    libc.hdr.types.locale_t
    libc.hdr.types.nl_item
    libc.src.__support.common
    libc.src.__support.macros.config
    ${wince_locale_deps}
)
