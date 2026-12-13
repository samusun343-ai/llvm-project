#!/bin/sh
# Microsoft C++ ABI RTTI smoke, stages R1/R2 (design/msvc-eh-rtti.md):
# RTTI defaults on for --target=armv5te-unknown-wince-msvc, the
# compiler emits ??_R0/??_R4 tables, and the self-contained
# runtime in wince-sysroot/crt/msvc_*.cpp (archived here as
# libwince-msvc-rt.a, the same archive the sysroot carries)
# provides type_info, __RTtypeid, __RTCastToVoid and
# __RTDynamicCast (down/cross/virtual-base casts, ambiguous and
# private-path failures; the reference-failure path throws
# std::bad_cast since stage E3 and is exercised by
# build-msvc-eh.sh, here it only has to link).  The smoke
# program is linked -nostdlib with its own malloc/free/abort
# stubs, so this runs right after the clang build, before the
# sysroot exists.  Exceptions default on since stage E1 (the
# exception runtime is covered by build-msvc-eh.sh; this TU
# throws nothing and is compiled -fno-unwind-tables, so no
# personality reference may appear), -fno-rtti must still opt
# out completely, and the default WinCE triple must still
# produce Itanium names (control).
#
# Inputs (environment, defaults match the CI layout):
#   CLANGXX just-built clang++ (default: build/bin/clang++)
#   NM      llvm-nm from the same build (default: build/bin/llvm-nm)
#   AR      llvm-ar from the same build (default: build/bin/llvm-ar)
#   READOBJ llvm-readobj (default: build/bin/llvm-readobj)
#   OUT_DIR output directory (default: build-msvc-rtti)
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SYSROOT_DIR="$SCRIPT_DIR/../wince-sysroot"
CLANGXX=${CLANGXX:-build/bin/clang++}
NM=${NM:-build/bin/llvm-nm}
AR=${AR:-build/bin/llvm-ar}
READOBJ=${READOBJ:-build/bin/llvm-readobj}
OUT_DIR=${OUT_DIR:-build-msvc-rtti}
SRC="$SCRIPT_DIR/msvc_rtti.cpp"
MSVC_TARGET="--target=armv5te-unknown-wince-msvc"
DEFAULT_TARGET="--target=armv5te-unknown-wince"
# No -frtti on purpose: RTTI must come from the driver default.
# -fno-exceptions -fno-unwind-tables because this TU throws
# nothing and the -nostdlib link has no libunwind for EHABI
# personality references (exceptions default on since stage
# E1; build-msvc-eh.sh covers them).  The explicit
# -fexceptions compile below overrides this.
CXXFLAGS="$MSVC_TARGET -mfloat-abi=soft -nostdlibinc -nostdinc++ \
  -I$SYSROOT_DIR/crt -O2 -Wall -Wextra -Werror \
  -fno-exceptions -fno-unwind-tables"

mkdir -p "$OUT_DIR"

fail() {
  echo "msvc-rtti: $*" >&2
  exit 1
}

# ---- smoke object: ??_R generation, runtime references -------------
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -c "$SRC" -o "$OUT_DIR/msvc_rtti.o"
"$NM" "$OUT_DIR/msvc_rtti.o" | tee "$OUT_DIR/msvc-rtti-nm.txt"

for sym in '??_R4Derived@@6B@' '??_7Derived@@6B@'; do
  grep -Fq "$sym" "$OUT_DIR/msvc-rtti-nm.txt" ||
    fail "expected RTTI symbol missing: $sym"
done
grep -Eq '\?\?_R0' "$OUT_DIR/msvc-rtti-nm.txt" ||
  fail "no ??_R0 TypeDescriptor emitted"
grep -Eq '\?\?_R4' "$OUT_DIR/msvc-rtti-nm.txt" ||
  fail "no ??_R4 CompleteObjectLocator emitted"
for sym in '__RTtypeid' '__RTCastToVoid' '__RTDynamicCast' \
           '??_7type_info@@6B@' \
           '?name@type_info@@QBAPBDXZ' '_purecall'; do
  grep -Fq " U $sym" "$OUT_DIR/msvc-rtti-nm.txt" ||
    fail "expected undefined runtime reference missing: $sym"
done
# Nothing from the Itanium world, and no exception runtime
# reference from a TU that throws nothing.
for bad in '_ZTI' '_ZTV' '__cxa_' '_CxxThrowException' \
           '__gxx_personality' '__wince_msvc_personality'; do
  if grep -Fq "$bad" "$OUT_DIR/msvc-rtti-nm.txt"; then
    fail "forbidden symbol substring present: $bad"
  fi
done

# Driver default must not disable RTTI; explicit -fno-rtti must
# reach cc1, explicit -frtti must be accepted.
# shellcheck disable=SC2086
"$CLANGXX" $MSVC_TARGET -nostdlibinc -nostdinc++ -### \
  -c "$SRC" -o "$OUT_DIR/unused.o" 2> "$OUT_DIR/msvc-rtti-driver.txt" || true
cat "$OUT_DIR/msvc-rtti-driver.txt"
if grep -Fq '"-fno-rtti"' "$OUT_DIR/msvc-rtti-driver.txt"; then
  fail "driver disabled RTTI by default for wince-msvc"
fi
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -frtti -c "$SRC" -o "$OUT_DIR/msvc_rtti_frtti.o"

# -fno-rtti opts out completely: no ??_R in a polymorphic TU.
# shellcheck disable=SC2086
"$CLANGXX" $MSVC_TARGET -mfloat-abi=soft -nostdlibinc -nostdinc++ \
  -DMSVC_ABI_EXPECTED -fno-rtti \
  -c "$SCRIPT_DIR/msvc_abi_mangle.cpp" -o "$OUT_DIR/msvc_nortti.o"
"$NM" "$OUT_DIR/msvc_nortti.o" > "$OUT_DIR/msvc-nortti-nm.txt"
if grep -Fq '??_R' "$OUT_DIR/msvc-nortti-nm.txt"; then
  fail "-fno-rtti still emitted ??_R RTTI data"
fi

# Asynchronous/SEH exceptions stay rejected (EHABI transport
# carries C++ exceptions only); -fexceptions itself is
# accepted since stage E1.
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -fexceptions -c "$SRC" \
  -o "$OUT_DIR/msvc_rtti_fexceptions.o"
for opt in -fasync-exceptions -fseh-exceptions; do
  # shellcheck disable=SC2086
  if "$CLANGXX" $MSVC_TARGET -nostdlibinc -nostdinc++ "$opt" \
       -c "$SRC" -o "$OUT_DIR/negative.o" 2> "$OUT_DIR/negative.txt"; then
    fail "$opt must still be rejected for armv5te-unknown-wince-msvc"
  fi
  grep -Fq "unsupported option '$opt' for target" \
    "$OUT_DIR/negative.txt" ||
    fail "rejection diagnostic for $opt missing"
done

# ---- runtime archive -------------------------------------------------
# The whole runtime, as in build-msvc-eh.sh: since E3 the RTTI
# members reference the bad_cast/bad_typeid throw helpers, so
# msvc_exception.o and msvc_eh.o are part of the archive and
# of this link.  msvc_exception.cpp is compiled with
# exceptions (its throw helpers are throw expressions); the
# rest -fno-exceptions but with unwind tables, so a thrown
# bad_cast can unwind through their frames.  CXXFLAGS carries
# -fno-exceptions -fno-unwind-tables for the smoke TU, hence
# the explicit overrides.
for src in msvc_type_info msvc_dynamic_cast msvc_terminate \
           msvc_purecall msvc_new_delete msvc_eh; do
  # shellcheck disable=SC2086
  "$CLANGXX" $CXXFLAGS -funwind-tables \
    -c "$SYSROOT_DIR/crt/$src.cpp" -o "$OUT_DIR/$src.o"
done
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -fexceptions -fcxx-exceptions -funwind-tables \
  -c "$SYSROOT_DIR/crt/msvc_exception.cpp" \
  -o "$OUT_DIR/msvc_exception.o"
"$AR" rcs "$OUT_DIR/libwince-msvc-rt.a" \
  "$OUT_DIR/msvc_type_info.o" "$OUT_DIR/msvc_dynamic_cast.o" \
  "$OUT_DIR/msvc_terminate.o" "$OUT_DIR/msvc_purecall.o" \
  "$OUT_DIR/msvc_new_delete.o" "$OUT_DIR/msvc_eh.o" \
  "$OUT_DIR/msvc_exception.o"
"$NM" "$OUT_DIR/libwince-msvc-rt.a" | tee "$OUT_DIR/msvc-rt-nm.txt"
for sym in '??_7type_info@@6B@' '__RTtypeid' '__RTCastToVoid' \
           '__RTDynamicCast' \
           '?name@type_info@@QBAPBDXZ' '?before@type_info@@QBA_NABV1@@Z' \
           '?hash_code@type_info@@QBAIXZ' '??8type_info@@QBA_NABV0@@Z' \
           '?terminate@@YAXXZ' '__std_terminate' '_purecall' \
           '??3@YAXPAX@Z' '??2@YAPAXI@Z' \
           '__wince_msvc_throw_bad_cast' \
           '__wince_msvc_throw_bad_typeid' \
           '__wince_msvc_personality_v0' '_CxxThrowException'; do
  grep -Eq " [TDRW] $(printf '%s' "$sym" | sed 's/[?]/\\?/g')\$" \
    "$OUT_DIR/msvc-rt-nm.txt" ||
    fail "runtime archive does not define: $sym"
done
for bad in '_ZTI' '_ZTV' '__cxa_'; do
  if grep -Fq "$bad" "$OUT_DIR/msvc-rt-nm.txt"; then
    fail "forbidden symbol substring in runtime archive: $bad"
  fi
done

# ---- link: -nostdlib exe closes against the runtime ------------------
# shellcheck disable=SC2086
"$CLANGXX" $MSVC_TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  "$OUT_DIR/msvc_rtti.o" -L"$OUT_DIR" -lwince-msvc-rt \
  -Wl,--entry,rtti_entry -Wl,--subsystem,windowsce:6.0 \
  -o "$OUT_DIR/msvc-rtti.exe"
"$READOBJ" --file-headers "$OUT_DIR/msvc-rtti.exe" |
  tee "$OUT_DIR/msvc-rtti-readobj.txt"
grep -q "Subsystem: IMAGE_SUBSYSTEM_WINDOWS_CE_GUI" \
  "$OUT_DIR/msvc-rtti-readobj.txt" ||
  fail "linked exe is not in the windowsce subsystem"
grep -Eq "AddressOfEntryPoint: 0x[0-9A-Fa-f]*[02468ACEace]$" \
  "$OUT_DIR/msvc-rtti-readobj.txt" ||
  fail "linked exe entry point is not an even (ARM-mode) address"

# ---- control: default triple stays Itanium ---------------------------
# shellcheck disable=SC2086
"$CLANGXX" $DEFAULT_TARGET -mfloat-abi=soft -nostdlibinc -nostdinc++ \
  -c "$SCRIPT_DIR/msvc_abi_mangle.cpp" \
  -o "$OUT_DIR/msvc_rtti_itanium.o"
"$NM" "$OUT_DIR/msvc_rtti_itanium.o" > "$OUT_DIR/msvc-rtti-nm-itanium.txt"
grep -Fq '_ZN6Sample3addEi' "$OUT_DIR/msvc-rtti-nm-itanium.txt" ||
  fail "default triple no longer produces Itanium mangling"
if grep -Fq '??_R' "$OUT_DIR/msvc-rtti-nm-itanium.txt"; then
  fail "default triple contaminated by Microsoft RTTI"
fi

echo "msvc-rtti: OK"
