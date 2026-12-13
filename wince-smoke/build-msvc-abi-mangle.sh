#!/bin/sh
# Microsoft C++ ABI Phase 1 smoke (design/msvc-abi.md): compile
# msvc_abi_mangle.cpp for --target=armv5te-unknown-wince-msvc and
# verify Microsoft mangling + Microsoft record layout, with
# exceptions defaulted off by the driver and RTTI defaulted on
# (stage R1, design/msvc-eh-rtti.md; the RTTI runtime itself is
# covered by build-msvc-rtti.sh).  Compile-only: no sysroot, no
# runtime, no link.  Also verifies the negative cases (explicit
# -fexceptions is rejected, as is clang-cl mode with the default
# triple) and the control case (default WinCE triple still
# produces Itanium names).
# clang-cl mode with the wince-msvc triple is covered by
# build-msvc-clang-cl.sh.
#
# Inputs (environment, defaults match the CI layout):
#   CLANG   just-built clang++ (default: build/bin/clang++)
#   NM      llvm-nm from the same build (default: build/bin/llvm-nm)
#   OUT_DIR output directory (default: build-msvc-abi)
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
CLANG=${CLANG:-build/bin/clang++}
NM=${NM:-build/bin/llvm-nm}
OUT_DIR=${OUT_DIR:-build-msvc-abi}
SRC="$SCRIPT_DIR/msvc_abi_mangle.cpp"
MSVC_TARGET="--target=armv5te-unknown-wince-msvc"
DEFAULT_TARGET="--target=armv5te-unknown-wince"

mkdir -p "$OUT_DIR"

fail() {
  echo "msvc-abi-mangle: $*" >&2
  exit 1
}

# ---- Microsoft C++ ABI flavour -------------------------------------
# -DMSVC_ABI_EXPECTED enables the Microsoft record-layout
# static_assert in the source.  No -fno-exceptions/-frtti on
# this line on purpose: both must come from the driver defaults.
# shellcheck disable=SC2086
"$CLANG" $MSVC_TARGET -mfloat-abi=soft -nostdlibinc -nostdinc++ \
  -DMSVC_ABI_EXPECTED -Wall -Wextra -Werror \
  -c "$SRC" -o "$OUT_DIR/msvc_abi_mangle.o"
"$NM" "$OUT_DIR/msvc_abi_mangle.o" | tee "$OUT_DIR/msvc-abi-nm.txt"

for sym in \
  '?add@Sample@@QAAHH@Z' \
  '??0Sample@@QAA@H@Z' \
  '??1Sample@@QAA@XZ' \
  '?get@Sample@@QBAHXZ' \
  '?twice@Sample@@SAHH@Z' \
  '?free_add@wince_msvc@@YAHHH@Z' \
  '??$add_t@H@@YAHHH@Z' \
  '?sample_global@@3HA' \
  '??_7Shape@@6B@' \
  '??_R4Shape@@6B@'; do
  grep -Fq "$sym" "$OUT_DIR/msvc-abi-nm.txt" ||
    fail "expected Microsoft-mangled symbol missing: $sym"
done

# Nothing from the Itanium world, and no exception/thread guard
# runtime references may leak in.  RTTI tables (??_R) are
# expected now that RTTI defaults on.
for bad in '_ZN' '__cxa_' '_CxxThrowException' '_Init_thread' \
           '__gxx_personality' '_purecall'; do
  if grep -Fq "$bad" "$OUT_DIR/msvc-abi-nm.txt"; then
    fail "forbidden symbol substring present: $bad"
  fi
done

# Driver defaults must reach cc1.  Threadsafe-statics are
# disabled with an explicit cc1 flag; exceptions are disabled by
# omission, because -fno-exceptions/-fno-cxx-exceptions are
# driver-only spellings that cc1 rejects as unknown (their
# NegFlag has no CC1Option), so assert the enabling forms are
# absent instead.  RTTI defaults on, so neither -fno-rtti nor
# -fno-rtti-data may appear.
# shellcheck disable=SC2086
"$CLANG" $MSVC_TARGET -nostdlibinc -nostdinc++ -### \
  -c "$SRC" -o "$OUT_DIR/unused.o" 2> "$OUT_DIR/msvc-abi-driver.txt" || true
cat "$OUT_DIR/msvc-abi-driver.txt"
for flag in '"-fno-threadsafe-statics"'; do
  grep -Fq "$flag" "$OUT_DIR/msvc-abi-driver.txt" ||
    fail "driver did not pass $flag to cc1"
done
for flag in '"-fexceptions"' '"-fcxx-exceptions"' \
            '"-fno-exceptions"' '"-fno-cxx-exceptions"' \
            '"-fno-rtti"' '"-fno-rtti-data"'; do
  if grep -Fq "$flag" "$OUT_DIR/msvc-abi-driver.txt"; then
    fail "driver passed $flag to cc1 (exceptions off by omission, RTTI on)"
  fi
done

# Mangling must not change with an explicit MSVC compatibility
# version (recorded for the CE-generation question; _MSC_VER is
# defined by the version flag, hence -DALLOW_MSC_VER).
# shellcheck disable=SC2086
"$CLANG" $MSVC_TARGET -mfloat-abi=soft -nostdlibinc -nostdinc++ \
  -DMSVC_ABI_EXPECTED -DALLOW_MSC_VER \
  -fms-compatibility-version=19.00 \
  -c "$SRC" -o "$OUT_DIR/msvc_abi_mangle_v19.o"
"$NM" "$OUT_DIR/msvc_abi_mangle_v19.o" > "$OUT_DIR/msvc-abi-nm-v19.txt"
grep -Fq '?add@Sample@@QAAHH@Z' "$OUT_DIR/msvc-abi-nm-v19.txt" ||
  fail "mangling changed with -fms-compatibility-version=19.00"

# Explicitly disabling exceptions (the default) must be
# accepted: these are driver spellings, claimed by the driver
# and never forwarded to cc1.
# shellcheck disable=SC2086
"$CLANG" $MSVC_TARGET -mfloat-abi=soft -nostdlibinc -nostdinc++ \
  -DMSVC_ABI_EXPECTED -fno-exceptions -fno-cxx-exceptions \
  -c "$SRC" -o "$OUT_DIR/msvc_abi_mangle_noeh.o"

# ---- negative checks -------------------------------------------------
for opt in -fexceptions -fcxx-exceptions -fasync-exceptions; do
  # shellcheck disable=SC2086
  if "$CLANG" $MSVC_TARGET -nostdlibinc -nostdinc++ "$opt" \
       -c "$SRC" -o "$OUT_DIR/negative.o" 2> "$OUT_DIR/negative.txt"; then
    fail "$opt must be rejected for armv5te-unknown-wince-msvc"
  fi
  cat "$OUT_DIR/negative.txt"
  grep -Fq "unsupported option '$opt' for target" \
    "$OUT_DIR/negative.txt" ||
    fail "rejection diagnostic for $opt missing"
done

# clang-cl mode is supported for the wince-msvc triple (see
# build-msvc-clang-cl.sh) but still rejected for the default
# Itanium WinCE triple: CL mode implies the Microsoft ABI, so
# the flavour must be named explicitly.
# shellcheck disable=SC2086
if "$CLANG" --driver-mode=cl $DEFAULT_TARGET -nostdlibinc -nostdinc++ \
     -c "$SRC" -o "$OUT_DIR/negative-cl.o" 2> "$OUT_DIR/negative-cl.txt"; then
  fail "clang-cl mode must be rejected for the default WinCE triple"
fi
cat "$OUT_DIR/negative-cl.txt"
grep -Fq "unsupported option '--driver-mode=cl' for target" \
  "$OUT_DIR/negative-cl.txt" ||
  fail "clang-cl rejection diagnostic missing"

# ---- control: default triple stays Itanium ---------------------------
# shellcheck disable=SC2086
"$CLANG" $DEFAULT_TARGET -mfloat-abi=soft -nostdlibinc -nostdinc++ \
  -Wall -Wextra -Werror \
  -c "$SRC" -o "$OUT_DIR/msvc_abi_mangle_itanium.o"
"$NM" "$OUT_DIR/msvc_abi_mangle_itanium.o" |
  tee "$OUT_DIR/msvc-abi-nm-itanium.txt"
grep -Fq '_ZN6Sample3addEi' "$OUT_DIR/msvc-abi-nm-itanium.txt" ||
  fail "default triple no longer produces Itanium mangling"
if grep -Fq '?add@Sample@@QAAHH@Z' "$OUT_DIR/msvc-abi-nm-itanium.txt"; then
  fail "default triple contaminated by Microsoft mangling"
fi

echo "msvc-abi-mangle: OK"
