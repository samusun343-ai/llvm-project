# In UTF8 mode the classification/conversion tables live in object
# libraries reached only through the wctype_utils header library;
# archive assembly does not follow that hop, so depend on the
# table objects directly or they are missing from libc.a.
set(wctype_table_deps "")
if("${LIBC_CONF_WCTYPE_MODE}" STREQUAL "LIBC_WCTYPE_MODE_UTF8")
  set(wctype_table_deps
      libc.src.__support.wctype.wctype_classification_utils
      libc.src.__support.wctype.wctype_conversion_utils)
endif()

add_entrypoint_object(
  iswalpha
  SRCS
    iswalpha.cpp
  HDRS
    iswalpha.h
  DEPENDS
    libc.src.__support.wctype_utils
    ${wctype_table_deps}
)

add_entrypoint_object(
  iswcntrl
  SRCS
    iswcntrl.cpp
  HDRS
    iswcntrl.h
  DEPENDS
    libc.src.__support.wctype_utils
    ${wctype_table_deps}
    libc.hdr.types.wint_t
)

add_entrypoint_object(
  iswdigit
  SRCS
    iswdigit.cpp
  HDRS
    iswdigit.h
  DEPENDS
    libc.src.__support.wctype_utils
    ${wctype_table_deps}
    libc.hdr.types.wint_t
)

add_entrypoint_object(
  iswalnum
  SRCS
    iswalnum.cpp
  HDRS
    iswalnum.h
  DEPENDS
    libc.src.__support.wctype_utils
    ${wctype_table_deps}
    libc.hdr.types.wint_t
)

add_entrypoint_object(
  iswgraph
  SRCS
    iswgraph.cpp
  HDRS
    iswgraph.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.wctype_utils
    ${wctype_table_deps}
    libc.hdr.types.wint_t
)

add_entrypoint_object(
  iswlower
  SRCS
    iswlower.cpp
  HDRS
    iswlower.h
  DEPENDS
    libc.src.__support.wctype_utils
    ${wctype_table_deps}
    libc.hdr.types.wint_t
)

add_entrypoint_object(
  iswspace
  SRCS
    iswspace.cpp
  HDRS
    iswspace.h
  DEPENDS
    libc.src.__support.wctype_utils
    ${wctype_table_deps}
    libc.hdr.types.wint_t
)

add_entrypoint_object(
  iswblank
  SRCS
    iswblank.cpp
  HDRS
    iswblank.h
  DEPENDS
    libc.src.__support.wctype_utils
    ${wctype_table_deps}
    libc.hdr.types.wint_t
)

add_entrypoint_object(
  iswxdigit
  SRCS
    iswxdigit.cpp
  HDRS
    iswxdigit.h
  DEPENDS
    libc.src.__support.wctype_utils
    ${wctype_table_deps}
    libc.hdr.types.wint_t
)

add_entrypoint_object(
  iswupper
  SRCS
    iswupper.cpp
  HDRS
    iswupper.h
  DEPENDS
    libc.hdr.types.wint_t
    libc.src.__support.wctype_utils
    ${wctype_table_deps}
)

add_entrypoint_object(
  iswpunct
  SRCS
    iswpunct.cpp
  HDRS
    iswpunct.h
  DEPENDS
    libc.src.__support.common
    libc.src.__support.wctype_utils
    ${wctype_table_deps}
    libc.hdr.types.wint_t
)

add_entrypoint_object(
  iswprint
  SRCS
    iswprint.cpp
  HDRS
    iswprint.h
  DEPENDS
    libc.src.__support.wctype_utils
    ${wctype_table_deps}
    libc.hdr.types.wint_t
)

add_entrypoint_object(
  iswctype
  SRCS
    iswctype.cpp
  HDRS
    iswctype.h
  DEPENDS
    libc.src.__support.wctype_impl
    libc.hdr.types.wctype_t
    libc.hdr.types.wint_t
)

add_entrypoint_object(
  wctype
  SRCS
    wctype.cpp
  HDRS
    wctype_impl.h
  DEPENDS
    libc.src.__support.wctype_impl
    libc.hdr.types.wctype_t
)

add_entrypoint_object(
  towlower
  SRCS
    towlower.cpp
  HDRS
    towlower.h
  DEPENDS
    libc.hdr.types.wint_t
    libc.src.__support.common
    libc.src.__support.wctype_utils
    ${wctype_table_deps}
)

add_entrypoint_object(
  towupper
  SRCS
    towupper.cpp
  HDRS
    towupper.h
  DEPENDS
    libc.hdr.types.wint_t
    libc.src.__support.common
    libc.src.__support.wctype_utils
    ${wctype_table_deps}
)
