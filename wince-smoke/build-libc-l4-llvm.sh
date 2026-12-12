#!/bin/sh
# Build libc-l4-llvm.exe: libc_l4_llvm.c + crt0 + LLVM libc/libm
# (fullbuild, config/wince) + compiler-rt builtins + coredll
# import library.  Migration stage L4 (design/libc-migration.md):
# pthread layer + PLATFORM thread mode (File/stdio/atexit locks
# real) + errno/thread_local separation.  libc-min is NOT linked.
#
# Inputs (environment, with defaults for the CI layout):
#   CLANG         just-built clang with the WinCE target
#                 (default: build/bin/clang)
#   DLLTOOL       llvm-dlltool from the same build
#                 (default: build/bin/llvm-dlltool)
#   BUILTINS      libclang_rt.builtins archive (required)
#   LIBUNWIND     libunwind archive (required; EHABI .exidx
#                 references __aeabi_unwind_cpp_pr0/1/2)
#   CRT_LIB       libwince-crt.a (default: build-sysroot/libwince-crt.a)
#   LLVM_LIBC_A   LLVM libc archive from the runtimes build
#                 (default: build-llvm-libc/libc/lib/libc.a)
#   LLVM_LIBM_A   LLVM libm archive from the same build
#                 (default: build-llvm-libc/libc/lib/libm.a)
#   LLVM_LIBC_INC generated public headers from the same build
#                 (default: build-llvm-libc/libc/include)
#   OUT_DIR       output directory (default: build-sysroot)
#
# The LLVM libc archive itself is built before this script runs:
#   cmake -S runtimes -B build-llvm-libc -G Ninja \
#     -C libc/cmake/caches/armv5te-unknown-wince.cmake \
#     -DCMAKE_C_COMPILER=$PWD/build/bin/clang \
#     -DCMAKE_CXX_COMPILER=$PWD/build/bin/clang++ \
#     -DCMAKE_AR=$PWD/build/bin/llvm-ar \
#     -DCMAKE_RANLIB=$PWD/build/bin/llvm-ranlib \
#     -DCMAKE_C_COMPILER_LAUNCHER=ccache \
#     -DCMAKE_CXX_COMPILER_LAUNCHER=ccache
#   cmake --build build-llvm-libc --target libc libm -j "$(nproc)"
#
# Archive order mirrors build-hello.sh: crt and libc reference each
# other (crt argv uses malloc; the OS layer uses crt UTF
# conversion), so both appear twice.  libc-min is NOT linked.
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
CLANG=${CLANG:-build/bin/clang}
DLLTOOL=${DLLTOOL:-build/bin/llvm-dlltool}
CRT_LIB=${CRT_LIB:-build-sysroot/libwince-crt.a}
LLVM_LIBC_A=${LLVM_LIBC_A:-build-llvm-libc/libc/lib/libc.a}
LLVM_LIBM_A=${LLVM_LIBM_A:-build-llvm-libc/libc/lib/libm.a}
LLVM_LIBC_INC=${LLVM_LIBC_INC:-build-llvm-libc/libc/include}
OUT_DIR=${OUT_DIR:-build-sysroot}
: "${BUILTINS:?set BUILTINS to the compiler-rt builtins archive path}"
: "${LIBUNWIND:?set LIBUNWIND to the libunwind archive path}"

mkdir -p "$OUT_DIR"

TARGET="-target armv5te-unknown-wince -mfloat-abi=soft"
INCLUDES="-nostdlibinc -I$LLVM_LIBC_INC"

# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -fno-builtin -Wall -Wextra \
  -c "$SCRIPT_DIR/libc_l4_llvm.c" -o "$OUT_DIR/libc-l4-llvm.o"
"$DLLTOOL" -m arm -d "$SCRIPT_DIR/../wince-sysroot/coredll.def" \
  -l "$OUT_DIR/coredll.lib"

# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/libc-l4-llvm.exe" \
  "$OUT_DIR/libc-l4-llvm.o" \
  "$CRT_LIB" "$LLVM_LIBC_A" "$LLVM_LIBM_A" "$CRT_LIB" "$LLVM_LIBC_A" \
  "$LLVM_LIBM_A" \
  "$LIBUNWIND" "$BUILTINS" "$OUT_DIR/coredll.lib" \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0

echo "built $OUT_DIR/libc-l4-llvm.exe"
