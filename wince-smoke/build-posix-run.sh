#!/bin/sh
# Build posix-run.exe: posix_run.cpp + crt0 + libc-min (POSIX layer:
# stat/dir/mmap/dlopen) + libc++ (threads ON, filesystem ON) +
# libc++abi + libunwind + compiler-rt builtins + coredll import
# library.  Phase 2c (see design/posix.md).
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
#   LIBCXX    libc++.a, threads + filesystem ON (required)
#   LIBCXX_INC directory containing the generated libc++ headers
#             (default: build-runtimes/include/c++/v1)
#   CRT_LIB   libwince-crt.a      (default: build-sysroot/libwince-crt.a)
#   LIBC_LIB  libwince-libc-min.a (default: build-sysroot/libwince-libc-min.a)
#   OUT_DIR   output directory    (default: build-sysroot)
#
# The libc-min archive must contain posix.o; the nm check below
# fails loudly when the CI archive list has not been updated yet.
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

# The POSIX layer must really be in libc-min, and libc++ must have
# been built with filesystem (operations.o references stat/opendir);
# fail loudly instead of linking a stub.
"$NM" "$LIBC_LIB" > "$OUT_DIR/libc-min-nm.txt"
for sym in stat fstat lstat opendir readdir closedir mkdir rmdir \
           truncate ftruncate fsync mmap munmap dlopen dlsym \
           dlclose dlerror statvfs realpath; do
  grep -Eq " [TW] ${sym}\$" "$OUT_DIR/libc-min-nm.txt" || {
    echo "libc-min archive does not define $sym (posix.o missing?)" >&2
    exit 1
  }
done
"$NM" "$LIBCXX" > "$OUT_DIR/libcxx-nm.txt"
grep -Eq " U (stat|opendir|statvfs)\$" "$OUT_DIR/libcxx-nm.txt" || {
  echo "libc++ archive does not reference stat/opendir (filesystem OFF?)" >&2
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
  -c "$SCRIPT_DIR/posix_run.cpp" -o "$OUT_DIR/posix_run.o"

"$DLLTOOL" -m arm -d "$SYSROOT_DIR/coredll.def" \
  -l "$OUT_DIR/coredll.lib"

# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/posix-run.exe" \
  "$OUT_DIR/posix_run.o" \
  "$CRT_LIB" "$LIBC_LIB" \
  "$LIBCXX" "$LIBCXXABI" "$LIBUNWIND" \
  "$CRT_LIB" "$LIBC_LIB" \
  "$BUILTINS" "$OUT_DIR/coredll.lib" \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0

echo "built $OUT_DIR/posix-run.exe"
