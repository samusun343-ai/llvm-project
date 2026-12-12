#!/bin/sh
# Build pthread-run.exe: pthread_run.cpp + crt0 + libc-min (pthread
# layer) + libc++ (threads ON, pthread API) + libc++abi (threads ON)
# + libunwind (threads ON, pthread_rwlock RWMutex) + compiler-rt
# builtins (emutls stack-range registration) + coredll import
# library.  Phase 2b (see design/pthread.md).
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
#   LIBCXX    libc++.a, threads ON + pthread API (required)
#   LIBCXX_INC directory containing the generated libc++ headers
#             (default: build-runtimes/include/c++/v1)
#   CRT_LIB   libwince-crt.a      (default: build-sysroot/libwince-crt.a)
#   LIBC_LIB  libwince-libc-min.a (default: build-sysroot/libwince-libc-min.a)
#   OUT_DIR   output directory    (default: build-sysroot)
#
# The libc-min archive must contain pthread.o; the nm check below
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

# The pthread layer must really be in libc-min, and libc++ must have
# been built with threads (std::thread support references
# pthread_create); fail loudly instead of linking a stub.
"$NM" "$LIBC_LIB" > "$OUT_DIR/libc-min-nm.txt"
for sym in pthread_create pthread_join pthread_mutex_lock \
           pthread_cond_wait pthread_rwlock_rdlock pthread_once \
           pthread_key_create __wince_pthread_init_main; do
  grep -Eq " [TW] ${sym}\$" "$OUT_DIR/libc-min-nm.txt" || {
    echo "libc-min archive does not define $sym (pthread.o missing?)" >&2
    exit 1
  }
done
"$NM" "$LIBCXX" > "$OUT_DIR/libcxx-nm.txt"
grep -Eq " U pthread_(create|mutex_lock|cond_wait|key_create)\$" "$OUT_DIR/libcxx-nm.txt" || {
  echo "libc++ archive does not reference pthread_create (threads OFF?)" >&2
  exit 1
}
# No desktop-Windows dependencies may leak in.  pthread_* references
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
  -c "$SCRIPT_DIR/pthread_run.cpp" -o "$OUT_DIR/pthread_run.o"

"$DLLTOOL" -m arm -d "$SYSROOT_DIR/coredll.def" \
  -l "$OUT_DIR/coredll.lib"

# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/pthread-run.exe" \
  "$OUT_DIR/pthread_run.o" \
  "$CRT_LIB" "$LIBC_LIB" \
  "$LIBCXX" "$LIBCXXABI" "$LIBUNWIND" \
  "$CRT_LIB" "$LIBC_LIB" \
  "$BUILTINS" "$OUT_DIR/coredll.lib" \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0

echo "built $OUT_DIR/pthread-run.exe"
