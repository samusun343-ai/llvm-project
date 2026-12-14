#!/bin/sh
# Microsoft C++ ABI Phase 1 smoke (design/msvc-abi.md): compile
# msvc_abi_mangle.cpp for --target=armv5te-unknown-wince-msvc and
# verify Microsoft mangling + Microsoft record layout, with
# exceptions and RTTI defaulted on by the driver (stages R1/E1,
# design/msvc-eh-rtti.md; the RTTI runtime is covered by
# build-msvc-rtti.sh, the exception runtime by
# build-msvc-eh.sh).  Compile-only: no sysroot, no runtime, no
# link.  Also verifies the negative cases (-fasync-exceptions
# and -fseh-exceptions are rejected, as is clang-cl mode with
# the default triple) and the control case (default WinCE
# triple still produces Itanium names).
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

# Driver defaults must reach cc1.  C++ exceptions default on
# (stage E1, EHABI transport), so -fexceptions and
# -fcxx-exceptions must appear and their negative forms must
# not.  RTTI defaults on, so neither -fno-rtti nor
# -fno-rtti-data may appear.  Threadsafe statics default on
# (stage E4, _Init_thread_* runtime in libwince-msvc-rt.a),
# so -fno-threadsafe-statics must not appear; the explicit
# opt-out is checked in build-msvc-init-thread.sh.
# shellcheck disable=SC2086
"$CLANG" $MSVC_TARGET -nostdlibinc -nostdinc++ -### \
  -c "$SRC" -o "$OUT_DIR/unused.o" 2> "$OUT_DIR/msvc-abi-driver.txt" || true
cat "$OUT_DIR/msvc-abi-driver.txt"
for flag in '"-fexceptions"' '"-fcxx-exceptions"'; do
  grep -Fq "$flag" "$OUT_DIR/msvc-abi-driver.txt" ||
    fail "driver did not pass $flag to cc1"
done
for flag in '"-fno-exceptions"' '"-fno-cxx-exceptions"' \
            '"-fasync-exceptions"' '"-fno-threadsafe-statics"' \
            '"-fno-rtti"' '"-fno-rtti-data"'; do
  if grep -Fq "$flag" "$OUT_DIR/msvc-abi-driver.txt"; then
    fail "driver passed $flag to cc1 (exceptions, RTTI and threadsafe statics default on)"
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

# Explicitly disabling exceptions must be accepted and must
# turn the default off.
# shellcheck disable=SC2086
"$CLANG" $MSVC_TARGET -mfloat-abi=soft -nostdlibinc -nostdinc++ \
  -DMSVC_ABI_EXPECTED -fno-exceptions -fno-cxx-exceptions \
  -c "$SRC" -o "$OUT_DIR/msvc_abi_mangle_noeh.o"

# ---- negative checks -------------------------------------------------
for opt in -fasync-exceptions -fseh-exceptions; do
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

# Entry points must not be mangled in the Microsoft flavour:
# crt0 references main/WinMain (and crt0_dll DllMain) by their
# plain names, so a mangled ?main@@YAHXZ leaves the startup's weak
# reference NULL and the process exits before main (QEMU
# artifact25: every MSVC-ABI C++ sample failed this way while the
# C samples passed).  FunctionDecl::isMSVCRTEntryPoint must
# recognise the WinCE MSVC environment.
cat > "$OUT_DIR/msvc_entry_points.cpp" <<'EOF'
typedef void *HINSTANCE;
int main() { return 0; }
int WinMain(HINSTANCE, HINSTANCE, char *, int) { return 0; }
int DllMain(HINSTANCE, unsigned long, void *) { return 1; }
EOF
# shellcheck disable=SC2086
"$CLANG" $MSVC_TARGET -mfloat-abi=soft -nostdlibinc -nostdinc++ \
  -c "$OUT_DIR/msvc_entry_points.cpp" -o "$OUT_DIR/msvc_entry_points.o"
"$NM" "$OUT_DIR/msvc_entry_points.o" | tee "$OUT_DIR/msvc-entry-nm.txt"
for sym in main WinMain DllMain; do
  grep -Eq " T $sym\$" "$OUT_DIR/msvc-entry-nm.txt" ||
    fail "entry point $sym not emitted unmangled"
done
for bad in '?main@@' '?WinMain@@' '?DllMain@@'; do
  if grep -Fq "$bad" "$OUT_DIR/msvc-entry-nm.txt"; then
    fail "entry point mangled: $bad"
  fi
done

echo "msvc-abi-mangle: OK"
