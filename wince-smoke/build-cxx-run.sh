#!/bin/sh
# Build cxx-run.exe: cxx_run.cpp + crt0 + libc-min + libc++ +
# libc++abi + libunwind (EHABI baremetal) + compiler-rt builtins +
# coredll import library.  Phase 3a (see design/libcxx.md).
#
# Inputs (environment, defaults match the CI layout):
#   CLANG     just-built clang with the WinCE target
#             (default: build/bin/clang)
#   DLLTOOL   llvm-dlltool from the same build
#             (default: build/bin/llvm-dlltool)
#   NM        llvm-nm from the same build (default: build/bin/llvm-nm)
#   BUILTINS  libclang_rt.builtins archive for armv5te-unknown-wince
#             (required; CI records its path in builtins-archive.txt)
#   LIBUNWIND libunwind.a, baremetal EHABI build (required)
#   LIBCXXABI libc++abi.a (required)
#   LIBCXX    libc++.a (required; runtimes build, cxx_static target)
#   LIBCXX_INC directory containing the generated libc++ headers
#             (default: build-runtimes/include/c++/v1)
#   CRT_LIB   libwince-crt.a      (default: build-sysroot/libwince-crt.a)
#   LIBC_LIB  libwince-libc-min.a (default: build-sysroot/libwince-libc-min.a)
#   OUT_DIR   output directory    (default: build-sysroot)
#
# Archive order: the sample references libc++ first; libc++ references
# libc++abi (exceptions, operator new) and libc-min (stdio, math
# forwarders are coredll imports, time, locale); libc++abi references
# libunwind and libc-min; crt/libc-min reference each other.  The
# repetition at the end closes the cycle without --start-group.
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

# libc++ must really provide the containers/stream/locale surface the
# sample uses; fail loudly instead of linking a stub.
"$NM" "$LIBCXX" > "$OUT_DIR/libcxx-nm.txt"
for sym in _ZNSt3__16localeC1EPKc _ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEi \
           _ZNSt3__113random_deviceclEv _ZNSt3__16chrono12steady_clock3nowEv; do
  grep -Eq " [TW] ${sym}\$" "$OUT_DIR/libcxx-nm.txt" || {
    echo "libc++ archive does not define $sym" >&2
    exit 1
  }
done
# No desktop-Windows dependencies may leak into libc++ either.
# pthread_* references are expected since Phase 2b (threads ON via
# the sysroot pthread layer) and resolve against libc-min.
if grep -Eq " U (TlsAlloc|TlsFree|_aligned_malloc|_aligned_free|dladdr|__imp_|SRWLOCK|InitOnce)" \
     "$OUT_DIR/libcxx-nm.txt"; then
  echo "libc++ archive references desktop-only symbols" >&2
  exit 1
fi

TARGET="-target armv5te-unknown-wince -mfloat-abi=soft"
INCLUDES="-nostdlibinc -nostdinc++ -I$LIBCXX_INC -I$SYSROOT_DIR/libc-min/include -I$SYSROOT_DIR/include"

# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -std=c++20 -funwind-tables -Wall -Wextra \
  -c "$SCRIPT_DIR/cxx_run.cpp" -o "$OUT_DIR/cxx_run.o"

"$DLLTOOL" -m arm -d "$SYSROOT_DIR/coredll.def" \
  -l "$OUT_DIR/coredll.lib"

# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/cxx-run.exe" \
  "$OUT_DIR/cxx_run.o" \
  "$CRT_LIB" "$LIBC_LIB" \
  "$LIBCXX" "$LIBCXXABI" "$LIBUNWIND" \
  "$CRT_LIB" "$LIBC_LIB" \
  "$BUILTINS" "$OUT_DIR/coredll.lib" \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0

echo "built $OUT_DIR/cxx-run.exe"
