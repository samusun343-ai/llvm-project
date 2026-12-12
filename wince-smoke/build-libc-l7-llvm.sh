#!/bin/sh
# Build libc-l7-llvm.exe: libc_l7_llvm.c + crt0 + LLVM libc/libm
# (fullbuild, config/wince) + compiler-rt builtins + coredll
# import library + ws2 import library.  Migration stage L7
# (design/libc-migration.md): the MSVC CRT names, the L3
# remainder (getegid/lchown/_exit) and the judgement-call
# surface (uuid, popen/pclose, system, getrandom,
# posix_memalign, ftrylockfile, putc_unlocked/putchar_unlocked,
# wcsftime), closing the section 9.1 inventory.  libc-min is
# NOT linked.  The sample includes the WinCE extension headers
# (io.h/direct.h/process.h/uuid/uuid.h from libc-min/include,
# wince/msvc_compat.h from ext-include) after the generated
# headers, matching the packaged sysroot layout.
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

# The L7 surface must really be in LLVM libc/libm; fail loudly
# instead of linking a stub.  This is the full section 9.1
# remainder (100 symbols).
"$NM" "$LLVM_LIBC_A" > "$OUT_DIR/llvm-libc-nm.txt"
for sym in _open _wopen _close _read _write _lseek _lseeki64 _access \
           _isatty _unlink _dup _dup2 _setmode _filelength \
           _filelengthi64 _tell _telli64 _eof _chsize _mkdir _rmdir \
           _getcwd _chdir _getdrive _chdrive _getpid _stat _fstat \
           _stricmp _strnicmp strcasecmp strncasecmp _memicmp \
           _strdup _strlwr _strupr _strrev _wcsicmp _wcsnicmp \
           _wcsdup _wcslwr _wcsupr _itoa _ltoa _ultoa _i64toa \
           _ui64toa _atoi64 _strtoi64 _strtoui64 _byteswap_ushort \
           _byteswap_ulong _byteswap_uint64 _splitpath _makepath \
           _fullpath _snprintf _vsnprintf _fileno _tzset _timezone \
           _daylight _tzname _strdate _strtime _setjmp _longjmp \
           getegid lchown _exit system posix_memalign getrandom \
           popen pclose ftrylockfile putc_unlocked putchar_unlocked \
           wcsftime uuid_generate uuid_generate_random \
           uuid_generate_time uuid_generate_time_safe uuid_clear \
           uuid_is_null uuid_compare uuid_copy uuid_unparse \
           uuid_unparse_lower uuid_unparse_upper uuid_parse; do
  grep -Eq " [TDBR] ${sym}\$" "$OUT_DIR/llvm-libc-nm.txt" || {
    echo "LLVM libc archive does not define $sym (stage L7 missing?)" >&2
    exit 1
  }
done
"$NM" "$LLVM_LIBM_A" > "$OUT_DIR/llvm-libm-nm.txt"
for sym in _finite _isnan _fpclass _hypot _copysign _chgsign _scalb _logb _nextafter; do
  grep -Eq " [TDBR] ${sym}\$" "$OUT_DIR/llvm-libm-nm.txt" || {
    echo "LLVM libm archive does not define $sym (stage L7 missing?)" >&2
    exit 1
  }
done

TARGET="-target armv5te-unknown-wince -mfloat-abi=soft"
INCLUDES="-nostdlibinc -I$LLVM_LIBC_INC -I$SCRIPT_DIR/../wince-sysroot/ext-include -I$SCRIPT_DIR/../wince-sysroot/libc-min/include"

# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -fno-builtin -Wall -Wextra \
  -c "$SCRIPT_DIR/libc_l7_llvm.c" -o "$OUT_DIR/libc-l7-llvm.o"
"$DLLTOOL" -m arm -d "$SCRIPT_DIR/../wince-sysroot/coredll.def" \
  -l "$OUT_DIR/coredll.lib"
"$DLLTOOL" -m arm -d "$SCRIPT_DIR/../wince-sysroot/ws2.def" \
  -l "$OUT_DIR/ws2.lib"

# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/libc-l7-llvm.exe" \
  "$OUT_DIR/libc-l7-llvm.o" \
  "$CRT_LIB" "$LLVM_LIBC_A" "$LLVM_LIBM_A" "$CRT_LIB" "$LLVM_LIBC_A" \
  "$LLVM_LIBM_A" \
  "$LIBUNWIND" "$BUILTINS" "$OUT_DIR/coredll.lib" "$OUT_DIR/ws2.lib" \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0

echo "built $OUT_DIR/libc-l7-llvm.exe"
