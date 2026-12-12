#!/bin/sh
# Build msvc-run.exe: MSVC-compatibility self-check (msvc_run.cpp,
# design/msvc.md).  Compiled with the WinCE driver defaults for
# MSVC surface (-fdeclspec -fms-extensions come from the driver;
# -fms-compatibility is deliberately NOT passed and _MSC_VER must
# stay undefined -- the sample #errors if it is defined).
#
# The sample contains #pragma comment(lib, "coredll.lib") and
# __pragma(comment(lib, "ws2.lib")).  With the WinCE CodeGen fix
# these become /DEFAULTLIB:... entries in .drectve; this script
# verifies that in the object file.  The link itself still uses
# the explicit archive list (same contract as build-mixed-run.sh),
# so the sample does not depend on the linker honouring
# /DEFAULTLIB search paths yet.
#
# Inputs (environment, defaults match the CI layout):
#   CLANG     just-built clang with the WinCE target
#             (default: build/bin/clang)
#   DLLTOOL   llvm-dlltool from the same build
#             (default: build/bin/llvm-dlltool)
#   NM        llvm-nm from the same build (default: build/bin/llvm-nm)
#   READOBJ   llvm-readobj (default: build/bin/llvm-readobj)
#   BUILTINS  libclang_rt.builtins archive (required)
#   LIBUNWIND libunwind.a, baremetal EHABI build (required)
#   LIBCXXABI libc++abi.a (required)
#   LIBCXX    libc++.a (required)
#   LIBCXX_INC directory containing the generated libc++ headers
#             (default: build-runtimes/include/c++/v1)
#   CRT_LIB   libwince-crt.a      (default: build-sysroot/libwince-crt.a)
#   LIBC_LIB  libwince-libc-min.a (default: build-sysroot/libwince-libc-min.a)
#   OUT_DIR   output directory    (default: build-sysroot)
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SYSROOT_DIR="$SCRIPT_DIR/../wince-sysroot"
CLANG=${CLANG:-build/bin/clang}
DLLTOOL=${DLLTOOL:-build/bin/llvm-dlltool}
NM=${NM:-build/bin/llvm-nm}
READOBJ=${READOBJ:-build/bin/llvm-readobj}
CRT_LIB=${CRT_LIB:-build-sysroot/libwince-crt.a}
LIBC_LIB=${LIBC_LIB:-build-sysroot/libwince-libc-min.a}
LIBCXX_INC=${LIBCXX_INC:-build-runtimes/include/c++/v1}
OUT_DIR=${OUT_DIR:-build-sysroot}
: "${BUILTINS:?set BUILTINS to the compiler-rt builtins archive path}"
: "${LIBUNWIND:?set LIBUNWIND to the baremetal libunwind.a path}"
: "${LIBCXXABI:?set LIBCXXABI to the libc++abi.a path}"
: "${LIBCXX:?set LIBCXX to the libc++.a path}"

mkdir -p "$OUT_DIR"

TARGET="-target armv5te-unknown-wince -mfloat-abi=soft"
INCLUDES="-nostdlibinc -nostdinc++ -I$LIBCXX_INC -I$SYSROOT_DIR/libc-min/include -I$SYSROOT_DIR/include"

# No -fdeclspec/-fms-extensions on this line on purpose: they are
# WinCE driver defaults and this sample proves it.  -Werror turns
# any "calling convention not supported" regression into a build
# failure instead of warning noise.
# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -std=c++20 -funwind-tables \
  -Wall -Wextra -Werror \
  -c "$SCRIPT_DIR/msvc_run.cpp" -o "$OUT_DIR/msvc_run.o"

# The MSVC-mangled asm-label symbol and the selectany variable
# must be present under exactly those names.
"$NM" "$OUT_DIR/msvc_run.o" > "$OUT_DIR/msvc-run-nm.txt"
grep -Fq "?add@Sample@@QAAHH@Z" "$OUT_DIR/msvc-run-nm.txt" || {
  echo "MSVC-mangled asm-label symbol missing" >&2
  exit 1
}
grep -Eq " [VD] selectany_var\$" "$OUT_DIR/msvc-run-nm.txt" || {
  echo "selectany_var missing" >&2
  exit 1
}

# #pragma comment(lib, ...) must have become /DEFAULTLIB in
# .drectve (not "-lcoredll.lib", not silently dropped).
if [ -x "$READOBJ" ]; then
  "$READOBJ" --coff-directives "$OUT_DIR/msvc_run.o" \
    > "$OUT_DIR/msvc-run-drectve.txt" 2>/dev/null || true
  grep -Fq "/DEFAULTLIB:coredll.lib" "$OUT_DIR/msvc-run-drectve.txt" || {
    echo "#pragma comment(lib) did not produce /DEFAULTLIB:coredll.lib" >&2
    cat "$OUT_DIR/msvc-run-drectve.txt" >&2
    exit 1
  }
else
  echo "llvm-readobj not found; skipping .drectve check"
fi

"$DLLTOOL" -m arm -d "$SYSROOT_DIR/coredll.def" \
  -l "$OUT_DIR/coredll.lib"
"$DLLTOOL" -m arm -d "$SYSROOT_DIR/ws2.def" \
  -l "$OUT_DIR/ws2.lib"

# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/msvc-run.exe" \
  "$OUT_DIR/msvc_run.o" \
  "$CRT_LIB" "$LIBC_LIB" \
  "$LIBCXX" "$LIBCXXABI" "$LIBUNWIND" \
  "$CRT_LIB" "$LIBC_LIB" \
  "$BUILTINS" "$OUT_DIR/coredll.lib" "$OUT_DIR/ws2.lib" \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0

echo "built $OUT_DIR/msvc-run.exe"
