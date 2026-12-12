#!/bin/sh
# Build ehabi-run.exe: ehabi_run.cpp + ehabi_run_c.c + crt0 +
# libc-min + libunwind (Phase 1d-4) + libc++abi (Phase 1d-5) +
# compiler-rt builtins + coredll import library.
#
# This is the first link that closes with the *real* EHABI
# personalities: __aeabi_unwind_cpp_pr0/1/2 from libunwind and
# __gxx_personality_v0 from libc++abi.  The temporary
# wince-sysroot/crt/ehabi_personality_stub.c (and the static smoke's
# ehabi_stubs.c) must NOT be on this link line; the nm check below
# fails the build if libunwind does not provide the personalities,
# so a stub cannot silently shadow the real unwinder.
#
# Inputs (environment, defaults match the CI layout):
#   CLANG     just-built clang with the WinCE target
#             (default: build/bin/clang)
#   DLLTOOL   llvm-dlltool from the same build
#             (default: build/bin/llvm-dlltool)
#   NM        llvm-nm from the same build (default: build/bin/llvm-nm)
#   BUILTINS  libclang_rt.builtins archive for armv5te-unknown-wince
#             (required; CI records its path in builtins-archive.txt)
#   LIBUNWIND libunwind.a, baremetal EHABI build (required;
#             see design/libunwind.md for the CMake configuration)
#   LIBCXXABI libc++abi.a, minimal exception core (required, 1d-5)
#   CRT_LIB   libwince-crt.a      (default: build-sysroot/libwince-crt.a)
#   LIBC_LIB  libwince-libc-min.a (default: build-sysroot/libwince-libc-min.a)
#   OUT_DIR   output directory    (default: build-sysroot)
#   EXTRA_CXXFLAGS  e.g. -DEHABI_RUN_NOEXCEPT_VIOLATION for the
#             separate terminate-path run (see ehabi_run.cpp)
#
# Archive order: crt/libc-min reference each other (see
# build-hello.sh); libc++abi references libunwind, malloc/abort and
# __cxa_atexit (libc-min) and emutls (builtins, for __cxa_eh_globals);
# libunwind references only abort/memcpy/memset and the linker's
# __exidx_start/__exidx_end.  Repeating crt/libc-min after
# libc++abi/libunwind closes the cycle without --start-group
# (LLD COFF does not need it, but archive order still matters).
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SYSROOT_DIR="$SCRIPT_DIR/../wince-sysroot"
CLANG=${CLANG:-build/bin/clang}
DLLTOOL=${DLLTOOL:-build/bin/llvm-dlltool}
NM=${NM:-build/bin/llvm-nm}
CRT_LIB=${CRT_LIB:-build-sysroot/libwince-crt.a}
LIBC_LIB=${LIBC_LIB:-build-sysroot/libwince-libc-min.a}
OUT_DIR=${OUT_DIR:-build-sysroot}
EXTRA_CXXFLAGS=${EXTRA_CXXFLAGS:-}
: "${BUILTINS:?set BUILTINS to the compiler-rt builtins archive path}"
: "${LIBUNWIND:?set LIBUNWIND to the baremetal libunwind.a path}"
: "${LIBCXXABI:?set LIBCXXABI to the libc++abi.a path}"

mkdir -p "$OUT_DIR"

# The personalities must come from libunwind itself.
"$NM" "$LIBUNWIND" > "$OUT_DIR/libunwind-nm.txt"
for sym in __aeabi_unwind_cpp_pr0 __aeabi_unwind_cpp_pr1 \
           __aeabi_unwind_cpp_pr2 _Unwind_RaiseException \
           _Unwind_Resume _Unwind_Backtrace; do
  grep -Eq " T ${sym}\$" "$OUT_DIR/libunwind-nm.txt" || {
    echo "libunwind archive does not define $sym" >&2
    exit 1
  }
done
"$NM" "$LIBCXXABI" > "$OUT_DIR/libcxxabi-nm.txt"
for sym in __gxx_personality_v0 __cxa_throw __cxa_begin_catch \
           __cxa_end_catch __cxa_allocate_exception; do
  grep -Eq " T ${sym}\$" "$OUT_DIR/libcxxabi-nm.txt" || {
    echo "libc++abi archive does not define $sym" >&2
    exit 1
  }
done

TARGET="-target armv5te-unknown-wince -mfloat-abi=soft"
INCLUDES="-nostdlibinc -I$SYSROOT_DIR/libc-min/include -I$SYSROOT_DIR/include"

# -funwind-tables is explicit on both TUs (the C frame needs an
# .exidx entry; do not rely on the driver default alone here).
# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -funwind-tables -Wall -Wextra \
  $EXTRA_CXXFLAGS -c "$SCRIPT_DIR/ehabi_run.cpp" \
  -o "$OUT_DIR/ehabi_run.o"
# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -funwind-tables -fno-builtin \
  -Wall -Wextra -c "$SCRIPT_DIR/ehabi_run_c.c" \
  -o "$OUT_DIR/ehabi_run_c.o"

"$DLLTOOL" -m arm -d "$SYSROOT_DIR/coredll.def" \
  -l "$OUT_DIR/coredll.lib"

# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/ehabi-run.exe" \
  "$OUT_DIR/ehabi_run.o" "$OUT_DIR/ehabi_run_c.o" \
  "$CRT_LIB" "$LIBC_LIB" \
  "$LIBCXXABI" "$LIBUNWIND" \
  "$CRT_LIB" "$LIBC_LIB" \
  "$BUILTINS" "$OUT_DIR/coredll.lib" \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0

echo "built $OUT_DIR/ehabi-run.exe"
