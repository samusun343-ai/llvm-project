#!/bin/sh
# Build wince_dll_test.dll + wince_dll_test2.dll + dll-run.exe:
# dll_run.cpp in both modes (DLL2 is the same DLL source with
# -DDLL2_BUILD, for the stage D2 DLL->DLL cross-boundary exception
# checks; the exe loads both by full path)
# (design/compiler-gaps.md chapter 4 stage D1, design/dll.md).
#
# The DLL link exercises the driver -shared path as far as the
# explicit-archive layout allows: -shared itself (LLD -dll,
# -Bstatic, --enable-auto-image-base, --out-implib for the import
# library, windowsce subsystem default) comes from the driver;
# entry and the library list are explicit because -nostdlib /
# -nostartfiles suppress the sysroot defaults in this layout.
# Exports: __declspec(dllexport) names from the source plus the
# ordinal-only @7 NONAME from wince_dll.def, passed as a linker
# input.  The exe links the generated import library with
# -Wl,--delayload=wince_dll_test.dll, so its one direct call is a
# delay-load *name* import from a self-built DLL (the path
# design/delayload.md left unmeasured); everything else goes
# through LoadLibraryW/GetProcAddressA/W at runtime.
#
# If SYSROOT points at a packaged sysroot (package-sysroot.sh) AND
# the crt archive already contains crt0_dll.o, a second DLL is also
# linked with pure driver defaults --
#   clang++ -shared --target=armv5te-unknown-wince --sysroot=$SYSROOT
# -- and statically checked, proving the user-facing command line.
# Until the CI crt archive list gains crt0_dll.o (design/dll.md CI
# section; workflow is not edited here), that check is skipped with
# a message and this script compiles crt0_dll.c directly, the same
# staging build-delay-run.sh used for delayimp.o.
#
# Inputs (environment, defaults match the CI layout; same contract
# as build-delay-run.sh):
#   CLANG     just-built clang with the WinCE target
#             (default: build/bin/clang)
#   DLLTOOL   llvm-dlltool from the same build
#             (default: build/bin/llvm-dlltool)
#   NM        llvm-nm from the same build (default: build/bin/llvm-nm)
#   BUILTINS  libclang_rt.builtins archive (required)
#   LIBUNWIND libunwind.a, baremetal EHABI build (required)
#   LIBCXXABI libc++abi.a (required)
#   LIBCXX    libc++.a (required)
#   LIBCXX_INC directory containing the generated libc++ headers
#             (default: build-runtimes/include/c++/v1)
#   CRT_LIB   libwince-crt.a      (default: build-sysroot/libwince-crt.a)
#   LIBC_LIB  libwince-libc-min.a (default: build-sysroot/libwince-libc-min.a)
#   OUT_DIR   output directory    (default: build-sysroot)
#   SYSROOT   packaged sysroot for the driver-defaults DLL link
#             (optional; see above)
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
#             OUT_SUFFIX renames only the exe: the DLL names
#             (wince_dll_test.dll / wince_dll_test2.dll) are
#             load-bearing (import library, .def LIBRARY line,
#             the exe's own LoadLibraryW path), so a parallel
#             flavor build must use its own OUT_DIR or it
#             overwrites the other flavor's DLLs.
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
SYSROOT=${SYSROOT:-}
: "${BUILTINS:?set BUILTINS to the compiler-rt builtins archive path}"
: "${LIBUNWIND:?set LIBUNWIND to the baremetal libunwind.a path}"
: "${LIBCXXABI:?set LIBCXXABI to the libc++abi.a path}"
: "${LIBCXX:?set LIBCXX to the libc++.a path}"

mkdir -p "$OUT_DIR"

TARGET="-target armv5te-unknown-wince -mfloat-abi=soft"
INCLUDES="-nostdlibinc -nostdinc++ -I$LIBCXX_INC $LIBC_INC_FLAGS -I$SYSROOT_DIR/crt"

# Where does DllMainCRTStartup come from?
"$NM" "$CRT_LIB" > "$OUT_DIR/crt-nm-dll.txt"
CRT0_DLL_OBJ=""
CRT_ARCHIVE_HAS_DLL=0
if grep -Eq " T DllMainCRTStartup\$" "$OUT_DIR/crt-nm-dll.txt"; then
  echo "DllMainCRTStartup: from $CRT_LIB (crt0_dll.o archive member)"
  CRT_ARCHIVE_HAS_DLL=1
else
  echo "DllMainCRTStartup: $CRT_LIB has no crt0_dll.o yet; compiling" \
       "wince-sysroot/crt/crt0_dll.c directly (CI archive list" \
       "update pending, see design/dll.md)"
  # Same flags as the CI crt compile step.
  # shellcheck disable=SC2086
  "$CLANG" $TARGET -nostdlibinc -fno-builtin -Wall -Wextra \
    -I"$SYSROOT_DIR/libc-min/include" -I"$SYSROOT_DIR/include" \
    -I"$SYSROOT_DIR/crt" \
    -c "$SYSROOT_DIR/crt/crt0_dll.c" -o "$OUT_DIR/crt0_dll.o"
  "$NM" "$OUT_DIR/crt0_dll.o" | grep -Eq " T DllMainCRTStartup\$" || {
    echo "crt0_dll.o does not define DllMainCRTStartup" >&2
    exit 1
  }
  CRT0_DLL_OBJ="$OUT_DIR/crt0_dll.o"
fi

# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -std=c++20 -funwind-tables -Wall -Wextra \
  -DDLL_BUILD \
  -c "$SCRIPT_DIR/dll_run.cpp" -o "$OUT_DIR/dll_test.o"
# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -std=c++20 -funwind-tables -Wall -Wextra \
  -c "$SCRIPT_DIR/dll_run.cpp" -o "$OUT_DIR/dll_run.o"

"$DLLTOOL" -m arm -d "$SYSROOT_DIR/coredll.def" \
  -l "$OUT_DIR/coredll.lib"
"$DLLTOOL" -m arm -d "$SYSROOT_DIR/ws2.def" \
  -l "$OUT_DIR/ws2.lib"

# DLL: driver -shared (subsystem, --out-implib, auto image base from
# the driver), explicit entry + archives.  The .def is a linker
# input.  Output name matters: the import library records
# wince_dll_test.dll, which is what the exe delay-loads by name.
# shellcheck disable=SC2086
"$CLANG" $TARGET -shared -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/wince_dll_test.dll" \
  "$OUT_DIR/dll_test.o" "$SCRIPT_DIR/wince_dll.def" $CRT0_DLL_OBJ \
  "$CRT_LIB" $LIBC_LIBS \
  "$LIBCXX" "$LIBCXXABI" "$LIBUNWIND" \
  "$CRT_LIB" $LIBC_LIBS \
  "$BUILTINS" "$OUT_DIR/coredll.lib" "$OUT_DIR/ws2.lib" \
  -Wl,--entry,DllMainCRTStartup

test -e "$OUT_DIR/wince_dll_test.lib" || {
  echo "driver -shared did not produce wince_dll_test.lib (--out-implib)" >&2
  exit 1
}

# DLL2: same source, second image.  No import library is used (the
# exe resolves everything with GetProcAddressA), but -shared still
# produces one; the .def LIBRARY name must match the output name.
# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -std=c++20 -funwind-tables -Wall -Wextra \
  -DDLL_BUILD -DDLL2_BUILD \
  -c "$SCRIPT_DIR/dll_run.cpp" -o "$OUT_DIR/dll_test2.o"
# shellcheck disable=SC2086
"$CLANG" $TARGET -shared -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/wince_dll_test2.dll" \
  "$OUT_DIR/dll_test2.o" "$SCRIPT_DIR/wince_dll2.def" $CRT0_DLL_OBJ \
  "$CRT_LIB" $LIBC_LIBS \
  "$LIBCXX" "$LIBCXXABI" "$LIBUNWIND" \
  "$CRT_LIB" $LIBC_LIBS \
  "$BUILTINS" "$OUT_DIR/coredll.lib" "$OUT_DIR/ws2.lib" \
  -Wl,--entry,DllMainCRTStartup

# Exe: delay-load name import from the self-built DLL.
# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/dll-run$OUT_SUFFIX.exe" \
  "$OUT_DIR/dll_run.o" \
  "$CRT_LIB" $LIBC_LIBS \
  "$LIBCXX" "$LIBCXXABI" "$LIBUNWIND" \
  "$CRT_LIB" $LIBC_LIBS \
  "$BUILTINS" "$OUT_DIR/coredll.lib" "$OUT_DIR/ws2.lib" \
  "$OUT_DIR/wince_dll_test.lib" \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0 \
  -Wl,--delayload=wince_dll_test.dll

# Static shape: DLL header/exports/reloc/exidx, exe delay directory
# naming the self-built DLL.
python3 "$SCRIPT_DIR/check_dll_pe.py" "$OUT_DIR/wince_dll_test.dll"
python3 "$SCRIPT_DIR/check_dll_pe.py" "$OUT_DIR/wince_dll_test2.dll"
# The exe must export the D2 unwind hub (crt0.c dllexport) or DLLs
# cannot register; check that statically here.
python3 "$SCRIPT_DIR/check_dll_pe.py" --hub-exe "$OUT_DIR/dll-run$OUT_SUFFIX.exe"
python3 "$SCRIPT_DIR/check_delay_pe.py" "$OUT_DIR/dll-run$OUT_SUFFIX.exe" \
  wince_dll_test.dll

# Pure driver-defaults DLL link, when a packaged sysroot with the
# DLL crt in its archive is available.
if [ -n "$SYSROOT" ] && [ "$CRT_ARCHIVE_HAS_DLL" = 1 ]; then
  mkdir -p "$OUT_DIR/driver-default"
  CLANGXX="$CLANG"
  case "$CLANG" in
    */clang) [ -e "${CLANG}++" ] && CLANGXX="${CLANG}++" ;;
  esac
  echo "driver-defaults DLL link: $CLANGXX -shared --sysroot=$SYSROOT"
  "$CLANGXX" --target=armv5te-unknown-wince --sysroot="$SYSROOT" \
    -fuse-ld=lld -shared -std=c++20 -funwind-tables \
    -I"$SYSROOT_DIR/crt" \
    -o "$OUT_DIR/driver-default/wince_dll_test.dll" \
    "$SCRIPT_DIR/dll_run.cpp" "$SCRIPT_DIR/wince_dll.def" \
    -DDLL_BUILD
  test -e "$OUT_DIR/driver-default/wince_dll_test.lib" || {
    echo "driver-defaults -shared produced no import library" >&2
    exit 1
  }
  python3 "$SCRIPT_DIR/check_dll_pe.py" \
    "$OUT_DIR/driver-default/wince_dll_test.dll"
else
  echo "driver-defaults DLL link skipped (SYSROOT unset or crt" \
       "archive has no crt0_dll.o yet; see design/dll.md)"
fi

echo "built $OUT_DIR/wince_dll_test.dll $OUT_DIR/wince_dll_test2.dll $OUT_DIR/dll-run$OUT_SUFFIX.exe"
