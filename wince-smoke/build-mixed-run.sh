#!/bin/sh
# Build mixed-run.exe: mixed_run.cpp compiled twice -- once for
# the WinCE default (ARM mode, contains main) and once with
# -mthumb (Thumb-1) -- linked into one executable with crt0 +
# libc (libc-min by default, LLVM libc with LIBC_FLAVOR=llvm)
# + libc++ + libc++abi + libunwind + compiler-rt
# builtins + coredll import library.  ARM/Thumb interworking
# sample; see design/mixed.md.
#
# The link itself is an ARM-mode link (no -mthumb at link time):
# the entry point is the ARM crt0/mainCRTStartup, so the PE entry
# RVA stays even and check_pe.py applies unchanged.  Thumb-ness
# of the Thumb TU's functions is carried by their symbol value
# LSB, not by a link flag.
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
# Archive order matches build-cxx-run.sh.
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
    ;;
  llvm)
    [ -f "$LLVM_LIBC_A" ] || { echo "LIBC_FLAVOR=llvm: no such LLVM_LIBC_A: $LLVM_LIBC_A" >&2; exit 1; }
    [ -f "$LLVM_LIBM_A" ] || { echo "LIBC_FLAVOR=llvm: no such LLVM_LIBM_A: $LLVM_LIBM_A" >&2; exit 1; }
    [ -d "$LLVM_LIBC_INC" ] || { echo "LIBC_FLAVOR=llvm: no such LLVM_LIBC_INC: $LLVM_LIBC_INC" >&2; exit 1; }
    LIBC_LIBS="$LLVM_LIBC_A $LLVM_LIBM_A"
    LIBC_INC_FLAGS="-I$LLVM_LIBC_INC -I$SYSROOT_DIR/ext-include -I$SYSROOT_DIR/libc-min/include"
    # LLVM libc socket members import ws2.dll by ordinal
    # (__wince_ws2_*); libc-min members that need it are only
    # pulled by samples that already link ws2.lib, this one is
    # not, so the llvm flavor adds it (unused import-library
    # members are not pulled).
    WS2_LIBS="$OUT_DIR/ws2.lib"
    ;;
  *) echo "LIBC_FLAVOR must be llvm or libc-min, got: $LIBC_FLAVOR" >&2; exit 1 ;;
esac
: "${BUILTINS:?set BUILTINS to the compiler-rt builtins archive path}"
: "${LIBUNWIND:?set LIBUNWIND to the baremetal libunwind.a path}"
: "${LIBCXXABI:?set LIBCXXABI to the libc++abi.a path}"
: "${LIBCXX:?set LIBCXX to the libc++.a path}"

mkdir -p "$OUT_DIR"

# The personalities must come from libunwind itself (same guard
# as build-ehabi-run.sh): the sample throws across modes, so a
# stub personality must not silently shadow the real unwinder.
"$NM" "$LIBUNWIND" > "$OUT_DIR/libunwind-nm.txt"
for sym in __aeabi_unwind_cpp_pr0 __aeabi_unwind_cpp_pr1 \
           __aeabi_unwind_cpp_pr2 _Unwind_RaiseException; do
  grep -Eq " T ${sym}\$" "$OUT_DIR/libunwind-nm.txt" || {
    echo "libunwind archive does not define $sym" >&2
    exit 1
  }
done

TARGET="-target armv5te-unknown-wince -mfloat-abi=soft"
INCLUDES="-nostdlibinc -nostdinc++ -I$LIBCXX_INC $LIBC_INC_FLAGS"

# -O1 on both TUs: the conditional/tail ARM->Thumb calls in the
# sample only become a predicated BL / tail B (the forms that
# need the linker's interworking veneer) with optimisation on.
# -funwind-tables is explicit so every frame has an .exidx entry.
# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -std=c++20 -O1 -funwind-tables \
  -Wall -Wextra -DMIXED_ARM_TU \
  -c "$SCRIPT_DIR/mixed_run.cpp" -o "$OUT_DIR/mixed_arm.o"
# shellcheck disable=SC2086
"$CLANG" $TARGET -mthumb $INCLUDES -std=c++20 -O1 -funwind-tables \
  -Wall -Wextra -DMIXED_THUMB_TU \
  -c "$SCRIPT_DIR/mixed_run.cpp" -o "$OUT_DIR/mixed_thumb.o"

# The Thumb TU's function symbols must carry the mode in their
# value LSB (odd), and the ARM TU's must be even.  llvm-nm prints
# the COFF symbol value; fail loudly here rather than producing
# an executable that dies in crt0 with no result file.
"$NM" "$OUT_DIR/mixed_thumb.o" > "$OUT_DIR/mixed-thumb-nm.txt"
"$NM" "$OUT_DIR/mixed_arm.o" > "$OUT_DIR/mixed-arm-nm.txt"
grep -Eq "[13579bdf] T thumb_add\$" "$OUT_DIR/mixed-thumb-nm.txt" || {
  echo "thumb_add symbol value is not odd (Thumb LSB missing)" >&2
  cat "$OUT_DIR/mixed-thumb-nm.txt" >&2
  exit 1
}
grep -Eq "[02468ace] T arm_add\$" "$OUT_DIR/mixed-arm-nm.txt" || {
  echo "arm_add symbol value is not even" >&2
  cat "$OUT_DIR/mixed-arm-nm.txt" >&2
  exit 1
}

"$DLLTOOL" -m arm -d "$SYSROOT_DIR/coredll.def" \
  -l "$OUT_DIR/coredll.lib"

if [ "$LIBC_FLAVOR" = llvm ]; then
  "$DLLTOOL" -m arm -d "$SYSROOT_DIR/ws2.def" -l "$OUT_DIR/ws2.lib"
fi

# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/mixed-run$OUT_SUFFIX.exe" \
  "$OUT_DIR/mixed_arm.o" "$OUT_DIR/mixed_thumb.o" \
  "$CRT_LIB" $LIBC_LIBS \
  "$LIBCXX" "$LIBCXXABI" "$LIBUNWIND" \
  "$CRT_LIB" $LIBC_LIBS \
  "$BUILTINS" "$OUT_DIR/coredll.lib" $WS2_LIBS \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0

echo "built $OUT_DIR/mixed-run$OUT_SUFFIX.exe"
