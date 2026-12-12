#!/bin/sh
# Build delay-run.exe + delay-fail-run.exe: delay_run.cpp (ws2.dll
# delay-loaded; DELAY_FAIL_MODE variant imports from a nonexistent
# DLL) + crt0 + libc (libc-min by default, LLVM libc with
# LIBC_FLAVOR=llvm; socket layer over ws2.dll either way) + libc++ +
# libc++abi + libunwind + compiler-rt builtins + coredll/ws2 import
# libraries.  Delay-load sample; see design/delayload.md.
#
# The delay-load request goes through the linker, not a driver
# option: the CrossWindows driver has no -delayload flag (that is
# MSVC cl syntax), -Wl,--delayload=ws2.dll is forwarded to the LLD
# MinGW emulation, which turns it into the COFF /delayload:ws2.dll
# handling.  Matching is by DLL name, case-insensitive, against the
# import library's LIBRARY name.
#
# Inputs (environment, defaults match the CI layout; same contract
# as build-socket-run.sh):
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
#   LIBCXX    libc++.a, threads ON (required)
#   LIBCXX_INC directory containing the generated libc++ headers
#             (default: build-runtimes/include/c++/v1)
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
#
# __delayLoadHelper2 lives in wince-sysroot/crt/delayimp.c.  The crt
# archive member list is explicit in CI, so until delayimp.o is
# added there this script compiles delayimp.c itself and links the
# object; once the archive provides the helper, the archive member
# is used instead (and this script then proves the archive path).
# Either way the nm check below fails loudly if neither provides it.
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
    WS2_LIBS=""
    DELAY_WS2_FLAG=""
    ;;
  llvm)
    [ -f "$LLVM_LIBC_A" ] || { echo "LIBC_FLAVOR=llvm: no such LLVM_LIBC_A: $LLVM_LIBC_A" >&2; exit 1; }
    [ -f "$LLVM_LIBM_A" ] || { echo "LIBC_FLAVOR=llvm: no such LLVM_LIBM_A: $LLVM_LIBM_A" >&2; exit 1; }
    [ -d "$LLVM_LIBC_INC" ] || { echo "LIBC_FLAVOR=llvm: no such LLVM_LIBC_INC: $LLVM_LIBC_INC" >&2; exit 1; }
    LIBC_LIBS="$LLVM_LIBC_A $LLVM_LIBM_A"
    LIBC_INC_FLAGS="-I$LLVM_LIBC_INC -I$SYSROOT_DIR/ext-include -I$SYSROOT_DIR/libc-min/include"
    # Same for delay-fail: if a pulled LLVM libc member imports
    # ws2, it must delay-load like delay-run's, not bind eagerly
    # (and not fail the link for a missing ws2.lib).
    WS2_LIBS="$OUT_DIR/ws2.lib"
    DELAY_WS2_FLAG="-Wl,--delayload=ws2.dll"
    ;;
  *) echo "LIBC_FLAVOR must be llvm or libc-min, got: $LIBC_FLAVOR" >&2; exit 1 ;;
esac
: "${BUILTINS:?set BUILTINS to the compiler-rt builtins archive path}"
: "${LIBUNWIND:?set LIBUNWIND to the baremetal libunwind.a path}"
: "${LIBCXXABI:?set LIBCXXABI to the libc++abi.a path}"
: "${LIBCXX:?set LIBCXX to the libc++.a path}"

mkdir -p "$OUT_DIR"

TARGET="-target armv5te-unknown-wince -mfloat-abi=soft"
INCLUDES="-nostdlibinc -nostdinc++ -I$LIBCXX_INC $LIBC_INC_FLAGS -I$SYSROOT_DIR/crt"

# Where does __delayLoadHelper2 come from?
"$NM" "$CRT_LIB" > "$OUT_DIR/crt-nm.txt"
DELAYIMP_OBJ=""
if grep -Eq " T __delayLoadHelper2\$" "$OUT_DIR/crt-nm.txt"; then
  echo "delay helper: from $CRT_LIB (delayimp.o archive member)"
else
  echo "delay helper: $CRT_LIB has no delayimp.o yet; compiling" \
       "wince-sysroot/crt/delayimp.c directly (CI archive list" \
       "update pending, see design/delayload.md)"
  # Same flags as the CI crt compile step.
  # shellcheck disable=SC2086
  "$CLANG" $TARGET -nostdlibinc -fno-builtin -Wall -Wextra \
    -I"$SYSROOT_DIR/libc-min/include" -I"$SYSROOT_DIR/include" \
    -I"$SYSROOT_DIR/crt" \
    -c "$SYSROOT_DIR/crt/delayimp.c" -o "$OUT_DIR/delayimp.o"
  "$NM" "$OUT_DIR/delayimp.o" | grep -Eq " T __delayLoadHelper2\$" || {
    echo "delayimp.o does not define __delayLoadHelper2" >&2
    exit 1
  }
  DELAYIMP_OBJ="$OUT_DIR/delayimp.o"
fi

# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -std=c++20 -funwind-tables -Wall -Wextra \
  -c "$SCRIPT_DIR/delay_run.cpp" -o "$OUT_DIR/delay_run.o"
# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -std=c++20 -funwind-tables -Wall -Wextra \
  -DDELAY_FAIL_MODE \
  -c "$SCRIPT_DIR/delay_run.cpp" -o "$OUT_DIR/delay_fail_run.o"

"$DLLTOOL" -m arm -d "$SYSROOT_DIR/coredll.def" \
  -l "$OUT_DIR/coredll.lib"
"$DLLTOOL" -m arm -d "$SYSROOT_DIR/ws2.def" \
  -l "$OUT_DIR/ws2.lib"
"$DLLTOOL" -m arm -d "$SCRIPT_DIR/delay_fail.def" \
  -l "$OUT_DIR/delay_fail.lib"

# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/delay-run$OUT_SUFFIX.exe" \
  "$OUT_DIR/delay_run.o" $DELAYIMP_OBJ \
  "$CRT_LIB" $LIBC_LIBS \
  "$LIBCXX" "$LIBCXXABI" "$LIBUNWIND" \
  "$CRT_LIB" $LIBC_LIBS \
  "$BUILTINS" "$OUT_DIR/coredll.lib" "$OUT_DIR/ws2.lib" \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0 \
  -Wl,--delayload=ws2.dll

# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/delay-fail-run$OUT_SUFFIX.exe" \
  "$OUT_DIR/delay_fail_run.o" $DELAYIMP_OBJ \
  "$CRT_LIB" $LIBC_LIBS \
  "$LIBCXX" "$LIBCXXABI" "$LIBUNWIND" \
  "$CRT_LIB" $LIBC_LIBS \
  "$BUILTINS" "$OUT_DIR/coredll.lib" "$OUT_DIR/delay_fail.lib" $WS2_LIBS \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0 \
  -Wl,--delayload=wince_no_such.dll $DELAY_WS2_FLAG

# Static shape: delay directory, ARM thunk/tail-merge bytes, even
# IAT initial values, delay DLL absent from normal imports.
python3 "$SCRIPT_DIR/check_delay_pe.py" "$OUT_DIR/delay-run$OUT_SUFFIX.exe" ws2.dll
python3 "$SCRIPT_DIR/check_delay_pe.py" "$OUT_DIR/delay-fail-run$OUT_SUFFIX.exe" \
  wince_no_such.dll

echo "built $OUT_DIR/delay-run$OUT_SUFFIX.exe $OUT_DIR/delay-fail-run$OUT_SUFFIX.exe"
