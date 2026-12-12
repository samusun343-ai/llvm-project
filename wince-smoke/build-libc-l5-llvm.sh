#!/bin/sh
# Build libc-l5-llvm.exe: libc_l5_llvm.c + crt0 + LLVM libc/libm
# (fullbuild, config/wince) + compiler-rt builtins + coredll
# import library + ws2 import library.  Migration stage L5
# (design/libc-migration.md):
# socket layer over ws2.dll (loopback TCP/UDP, socketpair/pipe, select/poll,
# local SO_RCVTIMEO/SNDTIMEO).  libc-min is NOT linked.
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
NM=${NM:-build/bin/llvm-nm}
CRT_LIB=${CRT_LIB:-build-sysroot/libwince-crt.a}
LLVM_LIBC_A=${LLVM_LIBC_A:-build-llvm-libc/libc/lib/libc.a}
LLVM_LIBM_A=${LLVM_LIBM_A:-build-llvm-libc/libc/lib/libm.a}
LLVM_LIBC_INC=${LLVM_LIBC_INC:-build-llvm-libc/libc/include}
OUT_DIR=${OUT_DIR:-build-sysroot}
: "${BUILTINS:?set BUILTINS to the compiler-rt builtins archive path}"
: "${LIBUNWIND:?set LIBUNWIND to the libunwind archive path}"

mkdir -p "$OUT_DIR"

# The socket layer must really be in LLVM libc; fail loudly
# instead of linking a stub.
"$NM" "$LLVM_LIBC_A" > "$OUT_DIR/llvm-libc-nm.txt"
for sym in socket bind listen accept accept4 connect send recv sendto \
           recvfrom sendmsg recvmsg shutdown setsockopt getsockopt \
           getsockname getpeername select pselect poll ppoll \
           getaddrinfo freeaddrinfo getnameinfo gai_strerror \
           gethostbyname gethostbyaddr getservbyname getservbyport \
           gethostname inet_pton inet_ntop inet_ntoa htons socketpair \
           pipe pipe2 _pipe h_errno in6addr_any in6addr_loopback; do
  grep -Eq " [TDBR] ${sym}\$" "$OUT_DIR/llvm-libc-nm.txt" || {
    echo "LLVM libc archive does not define $sym (stage L5 missing?)" >&2
    exit 1
  }
done

TARGET="-target armv5te-unknown-wince -mfloat-abi=soft"
INCLUDES="-nostdlibinc -I$LLVM_LIBC_INC"

# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -fno-builtin -Wall -Wextra \
  -c "$SCRIPT_DIR/libc_l5_llvm.c" -o "$OUT_DIR/libc-l5-llvm.o"
"$DLLTOOL" -m arm -d "$SCRIPT_DIR/../wince-sysroot/coredll.def" \
  -l "$OUT_DIR/coredll.lib"
"$DLLTOOL" -m arm -d "$SCRIPT_DIR/../wince-sysroot/ws2.def" \
  -l "$OUT_DIR/ws2.lib"

# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/libc-l5-llvm.exe" \
  "$OUT_DIR/libc-l5-llvm.o" \
  "$CRT_LIB" "$LLVM_LIBC_A" "$LLVM_LIBM_A" "$CRT_LIB" "$LLVM_LIBC_A" \
  "$LLVM_LIBM_A" \
  "$LIBUNWIND" "$BUILTINS" "$OUT_DIR/coredll.lib" "$OUT_DIR/ws2.lib" \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0

echo "built $OUT_DIR/libc-l5-llvm.exe"
