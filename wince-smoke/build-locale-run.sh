#!/bin/sh
# Build locale-run.exe: locale_run.cpp + crt0 + libc-min (built-in
# locales + time zones) + libc++ (localization ON) + libc++abi +
# libunwind + compiler-rt builtins + coredll import library.
# See design/locale.md.
#
# Inputs (environment, defaults match the CI layout):
#   CLANG     just-built clang with the WinCE target
#             (default: build/bin/clang)
#   DLLTOOL   llvm-dlltool from the same build
#             (default: build/bin/llvm-dlltool)
#   NM        llvm-nm from the same build (default: build/bin/llvm-nm)
#   BUILTINS  libclang_rt.builtins archive for armv5te-unknown-wince
#             (required; CI records its path in builtins-archive.txt)
#   LIBUNWIND libunwind.a, baremetal EHABI build with threads ON
#             (required)
#   LIBCXXABI libc++abi.a, threads ON + pthread API (required)
#   LIBCXX    libc++.a, localization ON (required)
#   LIBCXX_INC directory containing the generated libc++ headers
#             (default: build-runtimes/include/c++/v1)
#   CRT_LIB   libwince-crt.a      (default: build-sysroot/libwince-crt.a)
#   LIBC_LIB  libwince-libc-min.a (default: build-sysroot/libwince-libc-min.a)
#   OUT_DIR   output directory    (default: build-sysroot)
#
# No new libc-min source files: the locale/tz work lives in the
# existing locale.o/time.o, so the CI archive list needs no change.
# The nm check below fails loudly if an old archive is used.
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SYSROOT_DIR="$SCRIPT_DIR/../wince-sysroot"
CLANG=${CLANG:-build/bin/clang}
DLLTOOL=${DLLTOOL:-build/bin/llvm-dlltool}
NM=${NM:-build/bin/llvm-nm}
CRT_LIB=${CRT_LIB:-build-sysroot/libwince-crt.a}
LIBC_LIB=${LIBC_LIB:-build-sysroot/libwince-libc-min.a}
LIBCXX_INC=${LIBCXX_INC:-build-runtimes/include/c++/v1}
OUT_DIR=${OUT_DIR:-build-sysroot}
: "${BUILTINS:?set BUILTINS to the compiler-rt builtins archive path}"
: "${LIBUNWIND:?set LIBUNWIND to the baremetal libunwind.a path}"
: "${LIBCXXABI:?set LIBCXXABI to the libc++abi.a path}"
: "${LIBCXX:?set LIBCXX to the libc++.a path}"

mkdir -p "$OUT_DIR"

# The locale/tz surface must really be in libc-min, and libc++ must
# have been built with localization (locale.o references
# newlocale/strftime_l); fail loudly instead of linking a stub.
"$NM" "$LIBC_LIB" > "$OUT_DIR/libc-min-nm.txt"
for sym in tzset localtime localtime_r mktime setlocale newlocale \
           uselocale freelocale localeconv nl_langinfo strftime \
           strftime_l; do
  grep -Eq " [TWU] ${sym}\$" "$OUT_DIR/libc-min-nm.txt" || {
    echo "libc-min archive does not provide $sym (stale locale.o/time.o?)" >&2
    exit 1
  }
done
# GetTimeZoneInformation is a dllimport coredll entry point, so the
# archive references __imp_GetTimeZoneInformation, not the bare name.
grep -Eq " U __imp_GetTimeZoneInformation\$" "$OUT_DIR/libc-min-nm.txt" || {
  echo "libc-min archive does not reference GetTimeZoneInformation (stale time.o?)" >&2
  exit 1
}
"$NM" "$LIBCXX" > "$OUT_DIR/libcxx-nm.txt"
grep -Eq " U (newlocale|strftime_l)\$" "$OUT_DIR/libcxx-nm.txt" || {
  echo "libc++ archive does not reference newlocale/strftime_l (localization OFF?)" >&2
  exit 1
}
# No desktop-Windows dependencies may leak in.  POSIX references
# are expected and resolve against libc-min.
if grep -Eq " U (TlsAlloc|TlsFree|_aligned_malloc|_aligned_free|dladdr|__imp_|SRWLOCK|InitOnce)" \
     "$OUT_DIR/libcxx-nm.txt"; then
  echo "libc++ archive references desktop-only symbols" >&2
  exit 1
fi

TARGET="-target armv5te-unknown-wince -mfloat-abi=soft"
INCLUDES="-nostdlibinc -nostdinc++ -I$LIBCXX_INC -I$SYSROOT_DIR/libc-min/include -I$SYSROOT_DIR/include"

# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -std=c++20 -funwind-tables -Wall -Wextra \
  -c "$SCRIPT_DIR/locale_run.cpp" -o "$OUT_DIR/locale_run.o"

"$DLLTOOL" -m arm -d "$SYSROOT_DIR/coredll.def" \
  -l "$OUT_DIR/coredll.lib"

# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/locale-run.exe" \
  "$OUT_DIR/locale_run.o" \
  "$CRT_LIB" "$LIBC_LIB" \
  "$LIBCXX" "$LIBCXXABI" "$LIBUNWIND" \
  "$CRT_LIB" "$LIBC_LIB" \
  "$BUILTINS" "$OUT_DIR/coredll.lib" \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0

echo "built $OUT_DIR/locale-run.exe"
