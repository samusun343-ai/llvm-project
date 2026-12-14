#!/bin/sh
# Microsoft C++ ABI thread-safe statics smoke, stage E4
# (design/msvc-eh-rtti.md): function-local statics for
# --target=armv5te-unknown-wince-msvc default to the
# Microsoft-ABI guard protocol (_Init_thread_header/footer/
# abort + _Init_thread_epoch) with the runtime in
# libwince-msvc-rt.a (wince-sysroot/crt/msvc_init_thread.cpp).
# -fno-threadsafe-statics and /Zc:threadSafeInit- opt out.
#
# The smoke program is linked -nostdlib with its own stubs, so
# this runs right after the clang build, before the sysroot
# exists.  CI checks the guard symbols/IR, links and inspects
# the PE, and runs the host verification of the protocol
# logic with real competing threads
# (msvc_init_thread_host_test.cpp against the real runtime
# TU).  The multi-threaded on-device check is the sysroot
# sample msvc_init_thread_sysroot.cpp (QEMU pass).  The
# default WinCE triple must still use __cxa_guard_* (control).
#
# Inputs (environment, defaults match the CI layout):
#   CLANG   just-built clang (default: build/bin/clang)
#   CLANGXX just-built clang++ (default: build/bin/clang++)
#   NM      llvm-nm from the same build (default: build/bin/llvm-nm)
#   AR      llvm-ar from the same build (default: build/bin/llvm-ar)
#   READOBJ llvm-readobj (default: build/bin/llvm-readobj)
#   HOSTCXX host C++ compiler for the protocol verification
#           (default: c++)
#   OUT_DIR output directory (default: build-msvc-init-thread)
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SYSROOT_DIR="$SCRIPT_DIR/../wince-sysroot"
CLANG=${CLANG:-build/bin/clang}
CLANGXX=${CLANGXX:-build/bin/clang++}
NM=${NM:-build/bin/llvm-nm}
AR=${AR:-build/bin/llvm-ar}
READOBJ=${READOBJ:-build/bin/llvm-readobj}
HOSTCXX=${HOSTCXX:-c++}
OUT_DIR=${OUT_DIR:-build-msvc-init-thread}
SRC="$SCRIPT_DIR/msvc_init_thread.cpp"
MSVC_TARGET="--target=armv5te-unknown-wince-msvc"
DEFAULT_TARGET="--target=armv5te-unknown-wince"
# No -fthreadsafe-statics on purpose: it must come from the
# driver default.
CXXFLAGS="$MSVC_TARGET -mfloat-abi=soft -nostdlibinc -nostdinc++ \
  -I$SYSROOT_DIR/crt -O2 -Wall -Wextra -Werror"

mkdir -p "$OUT_DIR"

fail() {
  echo "msvc-init-thread: $*" >&2
  exit 1
}

# ---- smoke object: guard protocol references ---------------------------
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -c "$SRC" -o "$OUT_DIR/msvc_init_thread.o"
"$NM" "$OUT_DIR/msvc_init_thread.o" | tee "$OUT_DIR/msvc-init-thread-nm.txt"
for sym in '_Init_thread_header' '_Init_thread_footer' \
           '_Init_thread_abort'; do
  grep -Fq " U $sym" "$OUT_DIR/msvc-init-thread-nm.txt" ||
    fail "expected undefined guard reference missing: $sym"
done
# _Init_thread_epoch is thread_local and WinCE uses emulated
# TLS, so the object references its emutls control variable
# (__emutls_v._Init_thread_epoch, resolved via
# __emutls_get_address), not a plain _Init_thread_epoch symbol.
grep -Fq ' U __emutls_v._Init_thread_epoch' \
  "$OUT_DIR/msvc-init-thread-nm.txt" ||
  fail "expected undefined guard reference missing: __emutls_v._Init_thread_epoch"
# Per-variable thread-safe guards ($TSS<n>) are emitted.
grep -Fq '$TSS' "$OUT_DIR/msvc-init-thread-nm.txt" ||
  fail "no \$TSS guard variable emitted"
for bad in '__cxa_guard' '__cxa_atexit' '_ZN'; do
  if grep -Fq "$bad" "$OUT_DIR/msvc-init-thread-nm.txt"; then
    fail "forbidden symbol substring present: $bad"
  fi
done

# ---- IR shape: guard > epoch fast path ---------------------------------
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -S -emit-llvm "$SRC" \
  -o "$OUT_DIR/msvc_init_thread.ll"
grep -Fq '@_Init_thread_epoch = external thread_local' \
  "$OUT_DIR/msvc_init_thread.ll" ||
  fail "epoch is not an external thread_local in IR"
grep -Fq 'icmp sgt' "$OUT_DIR/msvc_init_thread.ll" ||
  fail "IR has no guard > epoch comparison"

# ---- driver: default on, explicit opt-outs ------------------------------
# shellcheck disable=SC2086
"$CLANGXX" $MSVC_TARGET -nostdlibinc -nostdinc++ -### \
  -c "$SRC" -o "$OUT_DIR/unused.o" \
  2> "$OUT_DIR/msvc-init-thread-driver.txt" || true
cat "$OUT_DIR/msvc-init-thread-driver.txt"
if grep -Fq '"-fno-threadsafe-statics"' \
     "$OUT_DIR/msvc-init-thread-driver.txt"; then
  fail "driver disabled threadsafe statics by default"
fi
# Explicit -fno-threadsafe-statics: flag reaches cc1 and the
# object carries no guard runtime references.
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -fno-threadsafe-statics \
  -c "$SRC" -o "$OUT_DIR/msvc_init_thread_nots.o"
"$NM" "$OUT_DIR/msvc_init_thread_nots.o" \
  > "$OUT_DIR/msvc-init-thread-nots-nm.txt"
if grep -Fq '_Init_thread' "$OUT_DIR/msvc-init-thread-nots-nm.txt"; then
  fail "-fno-threadsafe-statics object still references _Init_thread_*"
fi
# clang-cl: default on, /Zc:threadSafeInit- opts out.
"$CLANG" --driver-mode=cl $MSVC_TARGET \
  /clang:-mfloat-abi=soft /clang:-nostdlibinc /clang:-nostdinc++ \
  /EHsc /c "$SRC" /Fo"$OUT_DIR/msvc_init_thread_cl.obj"
"$NM" "$OUT_DIR/msvc_init_thread_cl.obj" \
  > "$OUT_DIR/msvc-init-thread-cl-nm.txt"
grep -Fq " U _Init_thread_header" "$OUT_DIR/msvc-init-thread-cl-nm.txt" ||
  fail "clang-cl object does not reference _Init_thread_header"
"$CLANG" --driver-mode=cl $MSVC_TARGET \
  /clang:-mfloat-abi=soft /clang:-nostdlibinc /clang:-nostdinc++ \
  /EHsc /Zc:threadSafeInit- /c "$SRC" \
  /Fo"$OUT_DIR/msvc_init_thread_cl_nots.obj"
"$NM" "$OUT_DIR/msvc_init_thread_cl_nots.obj" \
  > "$OUT_DIR/msvc-init-thread-cl-nots-nm.txt"
if grep -Fq '_Init_thread' "$OUT_DIR/msvc-init-thread-cl-nots-nm.txt"; then
  fail "/Zc:threadSafeInit- object still references _Init_thread_*"
fi

# ---- runtime archive -----------------------------------------------------
# Same TU set as build-msvc-eh.sh plus msvc_init_thread.cpp.
# The init-thread TU is compiled -fno-ms-tls-guards: its
# _Init_thread_epoch has a constant initializer, so accessing
# it must not emit the __tls_guard check that would drag the
# dynamic-TLS runtime into every magic-static program.
for src in msvc_type_info msvc_dynamic_cast msvc_terminate \
           msvc_purecall msvc_new_delete msvc_eh; do
  # shellcheck disable=SC2086
  "$CLANGXX" $CXXFLAGS -fno-exceptions \
    -c "$SYSROOT_DIR/crt/$src.cpp" -o "$OUT_DIR/rt_$src.o"
done
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -fno-exceptions -fno-ms-tls-guards \
  -c "$SYSROOT_DIR/crt/msvc_init_thread.cpp" \
  -o "$OUT_DIR/rt_msvc_init_thread.o"
"$NM" "$OUT_DIR/rt_msvc_init_thread.o" \
  | tee "$OUT_DIR/msvc-init-thread-rt-nm.txt"
for sym in '_Init_thread_header' '_Init_thread_footer' \
           '_Init_thread_abort'; do
  grep -Eq " [TDB] $sym\$" "$OUT_DIR/msvc-init-thread-rt-nm.txt" ||
    fail "runtime TU does not define: $sym"
done
# The epoch definition likewise lands in the emutls control
# variable (with its __emutls_t template), not a plain symbol.
grep -Eq ' [DB] __emutls_v\._Init_thread_epoch$' \
  "$OUT_DIR/msvc-init-thread-rt-nm.txt" ||
  fail "runtime TU does not define: __emutls_v._Init_thread_epoch"
for bad in '__tls_guard' '__dyn_tls' '__cxa_guard'; do
  if grep -Fq "$bad" "$OUT_DIR/msvc-init-thread-rt-nm.txt"; then
    fail "runtime TU must not reference: $bad"
  fi
done
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS \
  -c "$SYSROOT_DIR/crt/msvc_exception.cpp" \
  -o "$OUT_DIR/rt_msvc_exception.o"
"$AR" rcs "$OUT_DIR/libwince-msvc-rt.a" \
  "$OUT_DIR/rt_msvc_type_info.o" "$OUT_DIR/rt_msvc_dynamic_cast.o" \
  "$OUT_DIR/rt_msvc_terminate.o" "$OUT_DIR/rt_msvc_purecall.o" \
  "$OUT_DIR/rt_msvc_new_delete.o" "$OUT_DIR/rt_msvc_eh.o" \
  "$OUT_DIR/rt_msvc_exception.o" "$OUT_DIR/rt_msvc_init_thread.o"

# ---- link: -nostdlib exe closes -----------------------------------------
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -c "$SCRIPT_DIR/msvc_init_thread_stubs.cpp" \
  -o "$OUT_DIR/msvc_init_thread_stubs.o"
# shellcheck disable=SC2086
"$CLANGXX" $MSVC_TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  "$OUT_DIR/msvc_init_thread.o" "$OUT_DIR/msvc_init_thread_stubs.o" \
  -L"$OUT_DIR" -lwince-msvc-rt \
  -Wl,--entry,init_thread_entry -Wl,--subsystem,windowsce:6.0 \
  -o "$OUT_DIR/msvc-init-thread.exe"
"$READOBJ" --file-headers "$OUT_DIR/msvc-init-thread.exe" |
  tee "$OUT_DIR/msvc-init-thread-readobj.txt"
grep -q "Subsystem: IMAGE_SUBSYSTEM_WINDOWS_CE_GUI" \
  "$OUT_DIR/msvc-init-thread-readobj.txt" ||
  fail "linked exe is not in the windowsce subsystem"
grep -Eq "AddressOfEntryPoint: 0x[0-9A-Fa-f]*[02468ACEace]$" \
  "$OUT_DIR/msvc-init-thread-readobj.txt" ||
  fail "linked exe entry point is not an even (ARM-mode) address"
python3 "$SCRIPT_DIR/check_ehabi.py" "$OUT_DIR/msvc-init-thread.exe" ||
  fail "linked exe EHABI tables failed check_ehabi.py"

# ---- host verification of the protocol logic ----------------------------
"$HOSTCXX" -std=c++17 -fno-exceptions -fno-rtti \
  -Wall -Wextra -Werror \
  -I"$SYSROOT_DIR/crt" -c "$SYSROOT_DIR/crt/msvc_init_thread.cpp" \
  -o "$OUT_DIR/msvc_init_thread_host.o"
"$HOSTCXX" -std=c++17 -Wall -Wextra -Werror \
  -I"$SYSROOT_DIR/crt" "$SCRIPT_DIR/msvc_init_thread_host_test.cpp" \
  "$OUT_DIR/msvc_init_thread_host.o" \
  -o "$OUT_DIR/msvc_init_thread_host_test" -pthread
"$OUT_DIR/msvc_init_thread_host_test" ||
  fail "host protocol verification failed"
# Recursive initialization must terminate (exit 42 from the
# terminate shim), not deadlock.
set +e
"$OUT_DIR/msvc_init_thread_host_test" recurse
recurse_status=$?
set -e
[ "$recurse_status" -eq 42 ] ||
  fail "recursive initialization exit $recurse_status, expected 42"

# ---- control: default triple stays Itanium guards -----------------------
# shellcheck disable=SC2086
"$CLANGXX" $DEFAULT_TARGET -mfloat-abi=soft -nostdlibinc -nostdinc++ \
  -I"$SYSROOT_DIR/crt" -O2 -Wall -Wextra -Werror \
  -c "$SRC" -o "$OUT_DIR/msvc_init_thread_itanium.o"
"$NM" "$OUT_DIR/msvc_init_thread_itanium.o" \
  > "$OUT_DIR/msvc-init-thread-nm-itanium.txt"
grep -Fq '__cxa_guard_acquire' "$OUT_DIR/msvc-init-thread-nm-itanium.txt" ||
  fail "default triple no longer uses __cxa_guard_acquire"
if grep -Fq '_Init_thread' "$OUT_DIR/msvc-init-thread-nm-itanium.txt"; then
  fail "default triple contaminated by _Init_thread_* guards"
fi

echo "msvc-init-thread: OK"
