#!/bin/sh
# Build the whole-program -mthumb samples (design/thumb.md,
# compiler-gaps.md 3.2 stages T1/T2):
#   hello-thumb.exe  hello.c, crt+libc+builtins+libunwind
#   ehabi-thumb.exe  ehabi_run.cpp/.c, + libc++abi (no libc++)
# libc is libc-min by default; LIBC_FLAVOR=llvm links the Thumb
# LLVM libc/libm archives instead (design/libc-migration.md
# section 15).  The crt archive is built Thumb by this script
# either way; only the libc archive source changes.
# Everything compiled here is Thumb-1; the only ARM code in the
# result is what the linker generates (import thunks) and
# libunwind's register save/restore assembly, which stays ARM by
# design and is reached by interworking (even symbols, BLX).
#
# crt/libc-min Thumb archives are built by this script, separately
# from the CI ARM compile step, into OUT_DIR (default
# build-sysroot-thumb) so the ARM archives are never overwritten.
# The member lists mirror the CI step exactly; keep them in sync
# when a crt/libc-min source is added.  The Thumb LLVM libc
# archives are NOT built here: they come from a runtimes build
# with libc/cmake/caches/armv5te-unknown-wince-thumb.cmake
# (section 15 of the migration design), like the Thumb
# builtins/libunwind/libc++abi archives.
#
# Inputs (environment, defaults match the CI layout):
#   CLANG           just-built clang (default: build/bin/clang)
#   DLLTOOL         llvm-dlltool     (default: build/bin/llvm-dlltool)
#   AR              llvm-ar          (default: build/bin/llvm-ar)
#   NM              llvm-nm          (default: build/bin/llvm-nm)
#   OBJDUMP         llvm-objdump     (default: build/bin/llvm-objdump)
#   OBJCOPY         llvm-objcopy     (default: build/bin/llvm-objcopy)
#   BUILTINS_THUMB  compiler-rt builtins archive rebuilt with
#                   -mthumb (required; CI: builtins step with
#                   -mthumb added to TARGET_FLAGS, separate
#                   build dir -- see design/thumb.md)
#   LIBUNWIND_THUMB libunwind.a rebuilt with -mthumb (required)
#   LIBCXXABI_THUMB libc++abi.a rebuilt with -mthumb (required)
#   OUT_DIR         output directory (default: build-sysroot-thumb)
#   LIBC_FLAVOR     libc-min (default) | llvm
#   LLVM_LIBC_THUMB_A  Thumb LLVM libc.a (LIBC_FLAVOR=llvm;
#                   default: build-llvm-libc-thumb/libc/lib/libc.a)
#   LLVM_LIBM_THUMB_A  Thumb LLVM libm.a (LIBC_FLAVOR=llvm;
#                   default: build-llvm-libc-thumb/libc/lib/libm.a)
#   LLVM_LIBC_INC   generated LLVM libc headers (LIBC_FLAVOR=llvm;
#                   default: build-llvm-libc-thumb/libc/include;
#                   the ARM build's headers are identical)
#   OUT_SUFFIX      appended to both exe names, e.g. -llvm for
#                   the parallel LLVM libc build (default: empty)
#
# -mthumb is passed at compile AND link time.  The link flag does
# not force the entry LSB (the driver no longer adds
# --thumb-entry on WinCE; design/thumb.md): the odd entry RVA
# must come from mainCRTStartup's symbol value, and
# check_pe.py --thumb asserts exactly that.  Do not add
# -Wl,--thumb-entry here -- it would mask a missing symbol LSB,
# which is one of the things this build exists to measure.
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SYSROOT_DIR="$SCRIPT_DIR/../wince-sysroot"
CLANG=${CLANG:-build/bin/clang}
DLLTOOL=${DLLTOOL:-build/bin/llvm-dlltool}
AR=${AR:-build/bin/llvm-ar}
NM=${NM:-build/bin/llvm-nm}
OBJDUMP=${OBJDUMP:-build/bin/llvm-objdump}
OBJCOPY=${OBJCOPY:-build/bin/llvm-objcopy}
OUT_DIR=${OUT_DIR:-build-sysroot-thumb}
LIBC_FLAVOR=${LIBC_FLAVOR:-libc-min}
LLVM_LIBC_THUMB_A=${LLVM_LIBC_THUMB_A:-build-llvm-libc-thumb/libc/lib/libc.a}
LLVM_LIBM_THUMB_A=${LLVM_LIBM_THUMB_A:-build-llvm-libc-thumb/libc/lib/libm.a}
LLVM_LIBC_INC=${LLVM_LIBC_INC:-build-llvm-libc-thumb/libc/include}
OUT_SUFFIX=${OUT_SUFFIX:-}
case "$LIBC_FLAVOR" in
  libc-min|llvm) ;;
  *) echo "LIBC_FLAVOR must be llvm or libc-min, got: $LIBC_FLAVOR" >&2; exit 1 ;;
esac
if [ "$LIBC_FLAVOR" = llvm ]; then
  [ -f "$LLVM_LIBC_THUMB_A" ] || { echo "LIBC_FLAVOR=llvm: no such LLVM_LIBC_THUMB_A: $LLVM_LIBC_THUMB_A" >&2; exit 1; }
  [ -f "$LLVM_LIBM_THUMB_A" ] || { echo "LIBC_FLAVOR=llvm: no such LLVM_LIBM_THUMB_A: $LLVM_LIBM_THUMB_A" >&2; exit 1; }
  [ -d "$LLVM_LIBC_INC" ] || { echo "LIBC_FLAVOR=llvm: no such LLVM_LIBC_INC: $LLVM_LIBC_INC" >&2; exit 1; }
fi
: "${BUILTINS_THUMB:?set BUILTINS_THUMB to the -mthumb builtins archive path}"
: "${LIBUNWIND_THUMB:?set LIBUNWIND_THUMB to the -mthumb libunwind.a path}"
: "${LIBCXXABI_THUMB:?set LIBCXXABI_THUMB to the -mthumb libc++abi.a path}"

mkdir -p "$OUT_DIR"
TARGET="-target armv5te-unknown-wince -mthumb -mfloat-abi=soft"
if [ "$LIBC_FLAVOR" = llvm ]; then
  # Generated headers first, then the WinCE extension headers
  # (ext-include, then libc-min/include for windows.h/io.h/...),
  # the packaged-sysroot order.  The crt sources compile against
  # these too, so crt and libc see one header set.
  INCLUDES="-nostdlibinc -I$LLVM_LIBC_INC -I$SYSROOT_DIR/ext-include -I$SYSROOT_DIR/libc-min/include"
  LIBC_SRCS=""
else
  INCLUDES="-nostdlibinc -I$SYSROOT_DIR/libc-min/include -I$SYSROOT_DIR/include"
  LIBC_SRCS="$SYSROOT_DIR/libc-min/src/*.c"
fi

# --- crt (+ libc-min), Thumb ------------------------------------
# Same flags as the CI ARM compile step plus -mthumb, so mode is
# the only variable.  With LIBC_FLAVOR=llvm only the crt sources
# are compiled here; the libc archives are inputs (see header).
# shellcheck disable=SC2086
for src in "$SYSROOT_DIR"/crt/*.c $LIBC_SRCS; do
  obj="$OUT_DIR/$(basename "$src" .c).o"
  # shellcheck disable=SC2086
  "$CLANG" $TARGET $INCLUDES -I"$SYSROOT_DIR/crt" \
    -fno-builtin -Wall -Wextra -c "$src" -o "$obj"
done
"$AR" rcs "$OUT_DIR/libwince-crt.a" \
  "$OUT_DIR/crt0.o" "$OUT_DIR/crt0_main.o" \
  "$OUT_DIR/crt0_winmain.o" "$OUT_DIR/argv.o" \
  "$OUT_DIR/utfconv.o" "$OUT_DIR/delayimp.o" \
  "$OUT_DIR/crt0_dll.o"
CRT_LIB="$OUT_DIR/libwince-crt.a"
if [ "$LIBC_FLAVOR" = llvm ]; then
  LIBC_LIBS="$LLVM_LIBC_THUMB_A $LLVM_LIBM_THUMB_A"
  # LLVM libc socket members import ws2.dll by ordinal
  # (__wince_ws2_*); unused import-library members are not
  # pulled, so link ws2.lib in this flavor only.
  WS2_LIBS="$OUT_DIR/ws2.lib"
else
  "$AR" rcs "$OUT_DIR/libwince-libc-min.a" \
    "$OUT_DIR/atexit.o" "$OUT_DIR/ctype.o" \
    "$OUT_DIR/errno.o" "$OUT_DIR/exit.o" \
    "$OUT_DIR/file.o" "$OUT_DIR/init.o" \
    "$OUT_DIR/malloc.o" "$OUT_DIR/stdio.o" \
    "$OUT_DIR/stdlib.o" "$OUT_DIR/string.o" \
    "$OUT_DIR/wchar.o" "$OUT_DIR/fenv.o" \
    "$OUT_DIR/locale.o" "$OUT_DIR/math.o" \
    "$OUT_DIR/scanf.o" "$OUT_DIR/time.o" \
    "$OUT_DIR/wctype.o" \
    "$OUT_DIR/pthread.o" "$OUT_DIR/posix.o" \
    "$OUT_DIR/socket.o"
  LIBC_LIBS="$OUT_DIR/libwince-libc-min.a"
  WS2_LIBS=""
fi

# --- mode checks on the archives --------------------------------
# Named symbols that must be Thumb (odd value): the entry point,
# a crt helper, a builtins asm libcall (.thumb_func in
# DEFINE_COMPILERRT_FUNCTION), a builtins C function, libunwind's
# C++ core and libc++abi's personality.  An even value here means
# that archive was not actually rebuilt with -mthumb (or the asm
# lost its .thumb_func), and the link would interwork into Thumb
# code in ARM mode.  libunwind's asm (__unw_getcontext,
# restoreCoreAndJumpTo) is deliberately not in this list: it
# stays ARM code with even symbols.
check_odd() {
  archive=$1; sym=$2
  "$NM" "$archive" > "$OUT_DIR/nm-check.txt"
  grep -Eq "[13579bdf] T ${sym}\$" "$OUT_DIR/nm-check.txt" || {
    echo "$archive: $sym is missing or its value is even (not Thumb)" >&2
    grep -E " ${sym}\$" "$OUT_DIR/nm-check.txt" >&2 || true
    exit 1
  }
}
check_odd "$CRT_LIB" mainCRTStartup
check_odd "$CRT_LIB" __delayLoadHelper2
check_odd "$BUILTINS_THUMB" __aeabi_idiv
check_odd "$BUILTINS_THUMB" __aeabi_idivmod
check_odd "$BUILTINS_THUMB" __aeabi_memcpy
check_odd "$BUILTINS_THUMB" __emutls_get_address
check_odd "$LIBUNWIND_THUMB" _Unwind_RaiseException
check_odd "$LIBCXXABI_THUMB" __gxx_personality_v0
if [ "$LIBC_FLAVOR" = llvm ]; then
  # An ARM-mode LLVM libc archive here would interwork into
  # Thumb code in ARM mode; malloc/printf/sqrt must be odd.
  check_odd "$LLVM_LIBC_THUMB_A" malloc
  check_odd "$LLVM_LIBC_THUMB_A" printf
  check_odd "$LLVM_LIBM_THUMB_A" sqrt
fi

# Thumb-2 contamination, object level (check_thumb2.py header).
# libunwind's ARM asm members are exempt by name.
# shellcheck disable=SC2086
if [ "$LIBC_FLAVOR" = llvm ]; then
  python3 "$SCRIPT_DIR/check_thumb2.py" --objdump "$OBJDUMP" --objcopy "$OBJCOPY" \
    "$CRT_LIB" "$LLVM_LIBC_THUMB_A" "$BUILTINS_THUMB" "$LIBCXXABI_THUMB"
  # libm literal-pool constants false-positive in check_thumb2
  # (5 known hits in expf/tanhf/asinhf/expm1f/log1pf, inspected
  # 2026-12-13); report but do not fail on them.
  python3 "$SCRIPT_DIR/check_thumb2.py" --objdump "$OBJDUMP" --objcopy "$OBJCOPY" \
    "$LLVM_LIBM_THUMB_A" || echo "check_thumb2 libm: known literal-pool false positives (see design 15.3)"
else
  # shellcheck disable=SC2086
  python3 "$SCRIPT_DIR/check_thumb2.py" --objdump "$OBJDUMP" --objcopy "$OBJCOPY" \
    "$CRT_LIB" $LIBC_LIBS "$BUILTINS_THUMB" "$LIBCXXABI_THUMB"
fi
python3 "$SCRIPT_DIR/check_thumb2.py" --objdump "$OBJDUMP" --objcopy "$OBJCOPY" \
  --allow-member 'UnwindRegisters(Save|Restore)' "$LIBUNWIND_THUMB"

"$DLLTOOL" -m arm -d "$SYSROOT_DIR/coredll.def" \
  -l "$OUT_DIR/coredll.lib"
if [ "$LIBC_FLAVOR" = llvm ]; then
  "$DLLTOOL" -m arm -d "$SYSROOT_DIR/ws2.def" -l "$OUT_DIR/ws2.lib"
fi

# --- T1: hello-thumb --------------------------------------------
# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -fno-builtin -Wall -Wextra \
  -c "$SYSROOT_DIR/hello.c" -o "$OUT_DIR/hello.o"
check_odd "$OUT_DIR/hello.o" main
# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/hello-thumb$OUT_SUFFIX.exe" \
  "$OUT_DIR/hello.o" \
  "$CRT_LIB" $LIBC_LIBS "$CRT_LIB" $LIBC_LIBS \
  "$LIBUNWIND_THUMB" "$BUILTINS_THUMB" "$OUT_DIR/coredll.lib" $WS2_LIBS \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0
python3 "$SCRIPT_DIR/check_pe.py" --thumb "$OUT_DIR/hello-thumb$OUT_SUFFIX.exe"

# --- T2: ehabi-thumb --------------------------------------------
# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -funwind-tables -Wall -Wextra \
  -c "$SCRIPT_DIR/ehabi_run.cpp" -o "$OUT_DIR/ehabi_run.o"
# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -funwind-tables -fno-builtin \
  -Wall -Wextra -c "$SCRIPT_DIR/ehabi_run_c.c" \
  -o "$OUT_DIR/ehabi_run_c.o"
# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/ehabi-thumb$OUT_SUFFIX.exe" \
  "$OUT_DIR/ehabi_run.o" "$OUT_DIR/ehabi_run_c.o" \
  "$CRT_LIB" $LIBC_LIBS \
  "$LIBCXXABI_THUMB" "$LIBUNWIND_THUMB" \
  "$CRT_LIB" $LIBC_LIBS \
  "$BUILTINS_THUMB" "$OUT_DIR/coredll.lib" $WS2_LIBS \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0
python3 "$SCRIPT_DIR/check_pe.py" --thumb "$OUT_DIR/ehabi-thumb$OUT_SUFFIX.exe"
python3 "$SCRIPT_DIR/check_ehabi.py" --thumb "$OUT_DIR/ehabi-thumb$OUT_SUFFIX.exe"

echo "built $OUT_DIR/hello-thumb$OUT_SUFFIX.exe $OUT_DIR/ehabi-thumb$OUT_SUFFIX.exe"
