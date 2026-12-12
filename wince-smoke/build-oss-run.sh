#!/bin/sh
# Build oss-zlib-run.exe / oss-lua-run.exe / oss-sqlite-run.exe:
# unmodified upstream zlib 1.3.1 / Lua 5.4.7 / SQLite 3.50.4
# (amalgamation) + the oss_*_run.c self-checks in this directory,
# linked against crt0 + libc (libc-min by default, LLVM libc
# with LIBC_FLAVOR=llvm) + compiler-rt builtins + coredll
# (and ws2, in case a pulled libc member references it).
# See design/oss.md for provenance, licences and the CI plan.
#
# The OSS sources are NOT in this repository.  CI (or a local
# checkout) fetches the pinned release archives, verifies their
# SHA-256, extracts them, and points these variables at the
# extracted trees:
#   ZLIB_DIR    zlib-1.3.1/                 (required)
#   LUA_DIR     lua-5.4.7/                  (required)
#   SQLITE_DIR  sqlite-amalgamation-3500400/ (required)
#
# Other inputs follow the existing build-*-run.sh convention:
#   CLANG     just-built clang with the WinCE target
#             (default: build/bin/clang)
#   DLLTOOL   llvm-dlltool from the same build
#             (default: build/bin/llvm-dlltool)
#   BUILTINS  libclang_rt.builtins archive for armv5te-unknown-wince
#             (required)
#   CRT_LIB   libwince-crt.a      (default: build-sysroot/libwince-crt.a)
#   LIBC_LIB  libwince-libc-min.a (default: build-sysroot/libwince-libc-min.a)
#   OUT_DIR   output directory    (default: build-sysroot)
#   LIBC_FLAVOR libc-min (default) | llvm -- which C library to
#             compile against and link (design/libc-migration.md
#             section 15).  llvm uses the generated headers plus
#             the WinCE extension headers (ext-include, then
#             libc-min/include for windows.h/io.h/... only, the
#             packaged-sysroot order) and links libc.a + libm.a;
#             libc-min is exactly the historical link.
#   LLVM_LIBC_A   LLVM libc archive (LIBC_FLAVOR=llvm;
#             default: build-llvm-libc/libc/lib/libc.a)
#   LLVM_LIBM_A   LLVM libm archive (LIBC_FLAVOR=llvm;
#             default: build-llvm-libc/libc/lib/libm.a)
#   LLVM_LIBC_INC generated LLVM libc headers (LIBC_FLAVOR=llvm;
#             default: build-llvm-libc/libc/include)
#   OUT_SUFFIX  appended to the output exe name(s), e.g. -llvm
#             for the parallel LLVM libc build (default: empty)
#             Objects land in OUT_DIR/oss-obj either way, so a
#             parallel flavor build recompiles them; use a
#             separate OUT_DIR to keep both object sets.
#
# Configuration choices (all documented upstream options, no
# source patches):
#   Lua:    -DLUA_USE_POSIX -DLUA_USE_DLOPEN
#           (the _WIN32_WCE path in luaconf.h already excludes
#           LUA_USE_WINDOWS; POSIX selects sigaction/popen/mkstemp,
#           DLOPEN selects dlopen over libc-min's posix.c)
#   SQLite: -DSQLITE_OS_UNIX=1 -DSQLITE_THREADSAFE=1
#           -DSQLITE_ENABLE_MATH_FUNCTIONS
#           (POSIX VFS over libc-min; the Win32 VFS needs a
#           windows.h surface this device does not provide, e.g.
#           GetCurrentProcessId does not exist here)
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SYSROOT_DIR="$SCRIPT_DIR/../wince-sysroot"
CLANG=${CLANG:-build/bin/clang}
DLLTOOL=${DLLTOOL:-build/bin/llvm-dlltool}
CRT_LIB=${CRT_LIB:-build-sysroot/libwince-crt.a}
LIBC_LIB=${LIBC_LIB:-build-sysroot/libwince-libc-min.a}
OUT_DIR=${OUT_DIR:-build-sysroot}

# C library flavor (see header): LIBC_LIBS / LIBC_INC_FLAGS are
# the only places the two flavors differ on compile/link lines.
LIBC_FLAVOR=${LIBC_FLAVOR:-libc-min}
LLVM_LIBC_A=${LLVM_LIBC_A:-build-llvm-libc/libc/lib/libc.a}
LLVM_LIBM_A=${LLVM_LIBM_A:-build-llvm-libc/libc/lib/libm.a}
LLVM_LIBC_INC=${LLVM_LIBC_INC:-build-llvm-libc/libc/include}
OUT_SUFFIX=${OUT_SUFFIX:-}
case "$LIBC_FLAVOR" in
  libc-min)
    LIBC_LIBS="$LIBC_LIB"
    LIBC_INC_FLAGS="-I$SYSROOT_DIR/libc-min/include -I$SYSROOT_DIR/include"
    ;;
  llvm)
    [ -f "$LLVM_LIBC_A" ] || { echo "LIBC_FLAVOR=llvm: no such LLVM_LIBC_A: $LLVM_LIBC_A" >&2; exit 1; }
    [ -f "$LLVM_LIBM_A" ] || { echo "LIBC_FLAVOR=llvm: no such LLVM_LIBM_A: $LLVM_LIBM_A" >&2; exit 1; }
    [ -d "$LLVM_LIBC_INC" ] || { echo "LIBC_FLAVOR=llvm: no such LLVM_LIBC_INC: $LLVM_LIBC_INC" >&2; exit 1; }
    LIBC_LIBS="$LLVM_LIBC_A $LLVM_LIBM_A"
    LIBC_INC_FLAGS="-I$LLVM_LIBC_INC -I$SYSROOT_DIR/ext-include -I$SYSROOT_DIR/libc-min/include"
    ;;
  *) echo "LIBC_FLAVOR must be llvm or libc-min, got: $LIBC_FLAVOR" >&2; exit 1 ;;
esac
: "${BUILTINS:?set BUILTINS to the compiler-rt builtins archive path}"
: "${LIBUNWIND:?set LIBUNWIND to the baremetal libunwind.a path (EHABI personalities)}"
: "${ZLIB_DIR:?set ZLIB_DIR to the extracted zlib-1.3.1 tree}"
: "${LUA_DIR:?set LUA_DIR to the extracted lua-5.4.7 tree}"
: "${SQLITE_DIR:?set SQLITE_DIR to the extracted sqlite-amalgamation tree}"

mkdir -p "$OUT_DIR/oss-obj"
TARGET="-target armv5te-unknown-wince -mfloat-abi=soft"
INCLUDES="-nostdlibinc $LIBC_INC_FLAGS"

# shellcheck disable=SC2086
compile() {
  # compile <src> <obj> [extra flags...]
  src=$1; obj=$2; shift 2
  "$CLANG" $TARGET $INCLUDES -O2 -Wall "$@" -c "$src" -o "$obj"
}

link_exe() {
  # link_exe <out.exe> <obj...>
  out=$1; shift
  # shellcheck disable=SC2086
  "$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
    -o "$out" "$@" \
    "$CRT_LIB" $LIBC_LIBS "$LIBUNWIND" "$CRT_LIB" $LIBC_LIBS \
    "$BUILTINS" "$OUT_DIR/coredll.lib" "$OUT_DIR/ws2.lib" \
    -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0
  echo "built $out"
}

"$DLLTOOL" -m arm -d "$SYSROOT_DIR/coredll.def" -l "$OUT_DIR/coredll.lib"
"$DLLTOOL" -m arm -d "$SYSROOT_DIR/ws2.def" -l "$OUT_DIR/ws2.lib"

# --- zlib: every root .c is the library (upstream README) ---
ZLIB_OBJS=""
for src in "$ZLIB_DIR"/*.c; do
  obj="$OUT_DIR/oss-obj/zlib-$(basename "$src" .c).o"
  compile "$src" "$obj" -I"$ZLIB_DIR"
  ZLIB_OBJS="$ZLIB_OBJS $obj"
done
compile "$SCRIPT_DIR/oss_zlib_run.c" "$OUT_DIR/oss-obj/oss_zlib_run.o" \
  -I"$ZLIB_DIR"
# shellcheck disable=SC2086
link_exe "$OUT_DIR/oss-zlib-run$OUT_SUFFIX.exe" \
  "$OUT_DIR/oss-obj/oss_zlib_run.o" $ZLIB_OBJS

# --- Lua: core + libraries, without the lua/luac front ends ---
LUA_OBJS=""
for src in "$LUA_DIR"/src/*.c; do
  case "$src" in */lua.c|*/luac.c) continue ;; esac
  obj="$OUT_DIR/oss-obj/lua-$(basename "$src" .c).o"
  compile "$src" "$obj" -I"$LUA_DIR/src" \
    -DLUA_USE_POSIX -DLUA_USE_DLOPEN
  LUA_OBJS="$LUA_OBJS $obj"
done
compile "$SCRIPT_DIR/oss_lua_run.c" "$OUT_DIR/oss-obj/oss_lua_run.o" \
  -I"$LUA_DIR/src"
# shellcheck disable=SC2086
link_exe "$OUT_DIR/oss-lua-run$OUT_SUFFIX.exe" \
  "$OUT_DIR/oss-obj/oss_lua_run.o" $LUA_OBJS

# --- SQLite: single amalgamation TU (slow: ~1 min at -O2) ---
compile "$SQLITE_DIR/sqlite3.c" "$OUT_DIR/oss-obj/sqlite3.o" \
  -I"$SQLITE_DIR" -DSQLITE_OS_UNIX=1 -DSQLITE_THREADSAFE=1 \
  -DSQLITE_ENABLE_MATH_FUNCTIONS
compile "$SCRIPT_DIR/oss_sqlite_run.c" "$OUT_DIR/oss-obj/oss_sqlite_run.o" \
  -I"$SQLITE_DIR"
link_exe "$OUT_DIR/oss-sqlite-run$OUT_SUFFIX.exe" \
  "$OUT_DIR/oss-obj/oss_sqlite_run.o" "$OUT_DIR/oss-obj/sqlite3.o"
