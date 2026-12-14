#!/bin/sh
# Microsoft C++ ABI exception smoke, stages E1-E3
# (design/msvc-eh-rtti.md): C++ exceptions for
# --target=armv5te-unknown-wince-msvc use the Microsoft type
# system (ThrowInfo/CatchableType/TypeDescriptor) over ARM
# EHABI landingpads, with __wince_msvc_personality_v0,
# _CxxThrowException and __wince_msvc_begin/end_catch from
# libwince-msvc-rt.a (wince-sysroot/crt/msvc_eh.cpp).
# Exceptions default on in the GCC-style driver, /EHsc enables
# them in clang-cl mode, and /EHa / -fseh-exceptions /
# -fasync-exceptions stay rejected (no SEH in this transport).
#
# The smoke program is linked -nostdlib with its own
# malloc/free/abort/_Unwind_*/emutls stubs, so this runs right
# after the clang build, before the sysroot exists.  CI links
# and inspects the PE (.exidx/.extab via check_ehabi.py) and
# runs the host-side fake verification of the personality
# logic (msvc_eh_host_test.cpp against the real runtime TU);
# running the ARM binary is part of the deferred QEMU pass.
# The default WinCE triple must still produce Itanium EH
# (control).
#
# E2 coverage in the smoke source: virtual-base catch,
# function-try-blocks, nested handlers, DLL-crossing
# exceptions (msvc_eh_dll.cpp throws, msvc_eh_dll_exe.cpp
# catches by decorated-name match across images), and a noexcept
# function whose escaping exception must reference
# std::terminate.  E3 executes the noexcept path under a
# set_terminate handler and adds std::exception/bad_alloc/
# bad_cast/bad_typeid (dynamic_cast reference failure and
# typeid(null) throw, operator new failure throws bad_alloc
# after the new-handler retry loop) and unexpected.
# Known deviation, not exercised here: catch(T *) also
# catches a thrown const T * (landingpad type tables have no
# room for the pointee-const flag).
#
# Inputs (environment, defaults match the CI layout):
#   CLANG   just-built clang (default: build/bin/clang)
#   CLANGXX just-built clang++ (default: build/bin/clang++)
#   NM      llvm-nm from the same build (default: build/bin/llvm-nm)
#   AR      llvm-ar from the same build (default: build/bin/llvm-ar)
#   READOBJ llvm-readobj (default: build/bin/llvm-readobj)
#   HOSTCXX host C++ compiler for the fake verification
#           (default: c++)
#   OUT_DIR output directory (default: build-msvc-eh)
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SYSROOT_DIR="$SCRIPT_DIR/../wince-sysroot"
CLANG=${CLANG:-build/bin/clang}
CLANGXX=${CLANGXX:-build/bin/clang++}
NM=${NM:-build/bin/llvm-nm}
AR=${AR:-build/bin/llvm-ar}
READOBJ=${READOBJ:-build/bin/llvm-readobj}
HOSTCXX=${HOSTCXX:-c++}
OUT_DIR=${OUT_DIR:-build-msvc-eh}
SRC="$SCRIPT_DIR/msvc_eh.cpp"
MSVC_TARGET="--target=armv5te-unknown-wince-msvc"
DEFAULT_TARGET="--target=armv5te-unknown-wince"
# No -fexceptions on purpose: exceptions must come from the
# driver default.  Unwind tables stay on (unlike the RTTI
# smoke) so .exidx/.extab are generated and checked.
CXXFLAGS="$MSVC_TARGET -mfloat-abi=soft -nostdlibinc -nostdinc++ \
  -I$SYSROOT_DIR/crt -O2 -Wall -Wextra -Werror"

mkdir -p "$OUT_DIR"

fail() {
  echo "msvc-eh: $*" >&2
  exit 1
}

# ---- smoke object: personality/throw/begin-catch references --------
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -c "$SRC" -o "$OUT_DIR/msvc_eh.o"
"$NM" "$OUT_DIR/msvc_eh.o" | tee "$OUT_DIR/msvc-eh-nm.txt"
for sym in '__wince_msvc_personality_v0' '_CxxThrowException' \
           '__wince_msvc_begin_catch' '__wince_msvc_end_catch' \
           '__wince_msvc_get_exception_ptr' \
           '__RTDynamicCast' '__RTtypeid'; do
  grep -Fq " U $sym" "$OUT_DIR/msvc-eh-nm.txt" ||
    fail "expected undefined runtime reference missing: $sym"
done
# ThrowInfo (_TI*), CatchableTypeArray (_CTA*) and
# TypeDescriptor (??_R0*) tables are emitted.
for sym in '_TI' '_CTA' '??_R0'; do
  grep -Fq "$sym" "$OUT_DIR/msvc-eh-nm.txt" ||
    fail "no $sym exception table emitted"
done
# The noexcept thrower must reference terminate (either name
# the compiler can emit; the runtime defines both).
grep -Eq ' U (\?terminate@@YAXXZ|__std_terminate)$' \
  "$OUT_DIR/msvc-eh-nm.txt" ||
  fail "noexcept function does not reference terminate"
# E3 handler registries and exception types are referenced
# under their Microsoft-ABI names.
for sym in '?set_terminate@std@@' '?get_terminate@std@@' \
           '?set_unexpected@std@@' '?get_unexpected@std@@' \
           '?set_new_handler@std@@' '?get_new_handler@std@@' \
           '?unexpected@std@@' '?nothrow@std@@' \
           'bad_alloc@std@@' 'bad_cast@std@@' 'bad_typeid@std@@'; do
  grep -Fq " U $sym" "$OUT_DIR/msvc-eh-nm.txt" ||
    grep -Fq "$sym" "$OUT_DIR/msvc-eh-nm.txt" ||
    fail "expected E3 reference missing: $sym"
done
# Nothing from the Itanium or WinEH worlds.
for bad in '__cxa_' '__gxx_personality' '__CxxFrameHandler' \
           '__C_specific_handler' '_except_handler'; do
  if grep -Fq "$bad" "$OUT_DIR/msvc-eh-nm.txt"; then
    fail "forbidden symbol substring present: $bad"
  fi
done

# ---- IR shape: landingpad, no funclets ------------------------------
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -S -emit-llvm "$SRC" -o "$OUT_DIR/msvc_eh.ll"
grep -Fq 'personality ptr @__wince_msvc_personality_v0' \
  "$OUT_DIR/msvc_eh.ll" ||
  fail "IR personality is not __wince_msvc_personality_v0"
grep -Fq 'landingpad' "$OUT_DIR/msvc_eh.ll" ||
  fail "IR has no landingpad"
for bad in 'catchpad' 'catchswitch' 'cleanuppad'; do
  if grep -Fq "$bad" "$OUT_DIR/msvc_eh.ll"; then
    fail "funclet instruction present in IR: $bad"
  fi
done

# ---- driver: defaults, /EHsc, SEH rejection -------------------------
# shellcheck disable=SC2086
"$CLANGXX" $MSVC_TARGET -nostdlibinc -nostdinc++ -### \
  -c "$SRC" -o "$OUT_DIR/unused.o" 2> "$OUT_DIR/msvc-eh-driver.txt" || true
cat "$OUT_DIR/msvc-eh-driver.txt"
grep -Fq '"-fcxx-exceptions"' "$OUT_DIR/msvc-eh-driver.txt" ||
  fail "driver did not default C++ exceptions on"
grep -Fq '"-fexceptions"' "$OUT_DIR/msvc-eh-driver.txt" ||
  fail "driver did not default exceptions on"
# Explicit -fexceptions accepted; -fno-exceptions opts out
# (checked on a throw-free TU: the smoke source needs EH).
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -fexceptions -c "$SRC" \
  -o "$OUT_DIR/msvc_eh_fexceptions.o"
# shellcheck disable=SC2086
"$CLANGXX" $MSVC_TARGET -mfloat-abi=soft -nostdlibinc -nostdinc++ \
  -fno-exceptions -fno-cxx-exceptions \
  -c "$SCRIPT_DIR/msvc_abi_mangle.cpp" -o "$OUT_DIR/msvc_eh_noeh.o"
for opt in -fasync-exceptions -fseh-exceptions; do
  # shellcheck disable=SC2086
  if "$CLANGXX" $MSVC_TARGET -nostdlibinc -nostdinc++ "$opt" \
       -c "$SRC" -o "$OUT_DIR/negative.o" 2> "$OUT_DIR/negative.txt"; then
    fail "$opt must be rejected for armv5te-unknown-wince-msvc"
  fi
  grep -Fq "unsupported option '$opt' for target" \
    "$OUT_DIR/negative.txt" ||
    fail "rejection diagnostic for $opt missing"
done
# clang-cl: /EHsc compiles the throwing source, /EHa rejected.
# shellcheck disable=SC2086
# The smoke source includes the runtime headers since E3.
"$CLANG" --driver-mode=cl $MSVC_TARGET \
  /clang:-mfloat-abi=soft /clang:-nostdlibinc /clang:-nostdinc++ \
  /I"$SYSROOT_DIR/crt" \
  /EHsc /c "$SRC" /Fo"$OUT_DIR/msvc_eh_cl.obj"
"$NM" "$OUT_DIR/msvc_eh_cl.obj" > "$OUT_DIR/msvc-eh-cl-nm.txt"
grep -Fq " U __wince_msvc_personality_v0" "$OUT_DIR/msvc-eh-cl-nm.txt" ||
  fail "/EHsc object does not reference the WinCE personality"
# shellcheck disable=SC2086
if "$CLANG" --driver-mode=cl $MSVC_TARGET \
     /clang:-nostdlibinc /clang:-nostdinc++ /EHa \
     /c "$SRC" /Fo"$OUT_DIR/negative.obj" 2> "$OUT_DIR/negative-cl.txt"; then
  fail "/EHa must be rejected for armv5te-unknown-wince-msvc"
fi
grep -Fq "unsupported option '/EHa' for target" \
  "$OUT_DIR/negative-cl.txt" ||
  fail "/EHa rejection diagnostic missing"

# ---- runtime archive --------------------------------------------------
# The runtime is compiled -fno-exceptions except
# msvc_exception.cpp, whose throw helpers are ordinary throw
# expressions so the compiler generates their ThrowInfo
# tables.  Unwind tables stay on for every runtime TU:
# exceptions thrown by the helpers (bad_cast out of
# __RTDynamicCast, bad_alloc out of operator new, a copy
# constructor throwing through _CxxThrowException, an
# unexpected handler throwing through std::unexpected) unwind
# through those frames, which need .exidx entries even though
# they have no landingpads.
# rt_ prefix: the runtime's msvc_eh.o must not overwrite the
# smoke program's msvc_eh.o above.
for src in msvc_type_info msvc_dynamic_cast msvc_terminate \
           msvc_purecall msvc_new_delete msvc_eh; do
  # shellcheck disable=SC2086
  "$CLANGXX" $CXXFLAGS -fno-exceptions \
    -c "$SYSROOT_DIR/crt/$src.cpp" -o "$OUT_DIR/rt_$src.o"
done
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS \
  -c "$SYSROOT_DIR/crt/msvc_exception.cpp" \
  -o "$OUT_DIR/rt_msvc_exception.o"
# The smoke source has function-local statics, guarded by the
# _Init_thread_* protocol since stage E4 (threadsafe statics
# default on); the archive must carry that runtime too.
# Compiled -fno-ms-tls-guards like in the sysroot build.
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -fno-exceptions -fno-ms-tls-guards \
  -c "$SYSROOT_DIR/crt/msvc_init_thread.cpp" \
  -o "$OUT_DIR/rt_msvc_init_thread.o"
"$AR" rcs "$OUT_DIR/libwince-msvc-rt.a" \
  "$OUT_DIR/rt_msvc_type_info.o" "$OUT_DIR/rt_msvc_dynamic_cast.o" \
  "$OUT_DIR/rt_msvc_terminate.o" "$OUT_DIR/rt_msvc_purecall.o" \
  "$OUT_DIR/rt_msvc_new_delete.o" "$OUT_DIR/rt_msvc_eh.o" \
  "$OUT_DIR/rt_msvc_exception.o" "$OUT_DIR/rt_msvc_init_thread.o"
"$NM" "$OUT_DIR/libwince-msvc-rt.a" | tee "$OUT_DIR/msvc-rt-nm.txt"
for sym in '__wince_msvc_personality_v0' '_CxxThrowException' \
           '__wince_msvc_begin_catch' '__wince_msvc_end_catch' \
           '__wince_msvc_get_exception_ptr' '__uncaught_exceptions' \
           '?uncaught_exceptions@std@@YAHXZ' \
           '?uncaught_exception@std@@YA_NXZ' \
           '?terminate@@YAXXZ' '__std_terminate' \
           '?terminate@std@@YAXXZ' '?unexpected@std@@YAXXZ' \
           '__wince_msvc_throw_bad_alloc' \
           '__wince_msvc_throw_bad_cast' \
           '__wince_msvc_throw_bad_typeid' \
           '??_7bad_alloc@std@@6B@' '??_7bad_cast@std@@6B@' \
           '??_7bad_typeid@std@@6B@' '??_7exception@std@@6B@'; do
  grep -Eq " [TDRW] $(printf '%s' "$sym" | sed 's/[?]/\\?/g')\$" \
    "$OUT_DIR/msvc-rt-nm.txt" ||
    fail "runtime archive does not define: $sym"
done
for sym in '?set_terminate@std@@' '?get_terminate@std@@' \
           '?set_unexpected@std@@' '?get_unexpected@std@@' \
           '?set_new_handler@std@@' '?get_new_handler@std@@' \
           '?what@exception@std@@' '?nothrow@std@@'; do
  grep -Fq "$sym" "$OUT_DIR/msvc-rt-nm.txt" ||
    fail "runtime archive does not define: $sym"
done
for bad in '_ZTI' '_ZTV' '__cxa_' '__gxx_personality'; do
  if grep -Fq "$bad" "$OUT_DIR/msvc-rt-nm.txt"; then
    fail "forbidden symbol substring in runtime archive: $bad"
  fi
done

# ---- link: -nostdlib exe closes, EHABI tables present -----------------
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -c "$SCRIPT_DIR/msvc_eh_stubs.cpp" \
  -o "$OUT_DIR/msvc_eh_stubs.o"
# shellcheck disable=SC2086
"$CLANGXX" $MSVC_TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  "$OUT_DIR/msvc_eh.o" "$OUT_DIR/msvc_eh_stubs.o" \
  -L"$OUT_DIR" -lwince-msvc-rt \
  -Wl,--entry,eh_entry -Wl,--subsystem,windowsce:6.0 \
  -o "$OUT_DIR/msvc-eh.exe"
"$READOBJ" --file-headers "$OUT_DIR/msvc-eh.exe" |
  tee "$OUT_DIR/msvc-eh-readobj.txt"
grep -q "Subsystem: IMAGE_SUBSYSTEM_WINDOWS_CE_GUI" \
  "$OUT_DIR/msvc-eh-readobj.txt" ||
  fail "linked exe is not in the windowsce subsystem"
grep -Eq "AddressOfEntryPoint: 0x[0-9A-Fa-f]*[02468ACEace]$" \
  "$OUT_DIR/msvc-eh-readobj.txt" ||
  fail "linked exe entry point is not an even (ARM-mode) address"
python3 "$SCRIPT_DIR/check_ehabi.py" "$OUT_DIR/msvc-eh.exe" ||
  fail "linked exe EHABI tables failed check_ehabi.py"

# ---- DLL crossing: DLL throws, exe catches ------------------------------
# Each image statically links libwince-msvc-rt.a and the stubs
# (per-image runtime state is the documented deviation); type
# matching across the boundary is by decorated name.
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -c "$SCRIPT_DIR/msvc_eh_dll.cpp" \
  -o "$OUT_DIR/msvc_eh_dll.o"
# shellcheck disable=SC2086
"$CLANGXX" $CXXFLAGS -c "$SCRIPT_DIR/msvc_eh_dll_exe.cpp" \
  -o "$OUT_DIR/msvc_eh_dll_exe.o"
# shellcheck disable=SC2086
"$CLANGXX" $MSVC_TARGET -nostdlib -nostartfiles -fuse-ld=lld -shared \
  "$OUT_DIR/msvc_eh_dll.o" "$OUT_DIR/msvc_eh_stubs.o" \
  -L"$OUT_DIR" -lwince-msvc-rt \
  -Wl,--entry,DllMainCRTStartup -Wl,--subsystem,windowsce:6.0 \
  -Wl,--out-implib,"$OUT_DIR/msvc_eh_dll.lib" \
  -o "$OUT_DIR/msvc_eh_dll.dll"
"$READOBJ" --file-headers --coff-exports "$OUT_DIR/msvc_eh_dll.dll" |
  tee "$OUT_DIR/msvc-eh-dll-readobj.txt"
grep -q "Subsystem: IMAGE_SUBSYSTEM_WINDOWS_CE_GUI" \
  "$OUT_DIR/msvc-eh-dll-readobj.txt" ||
  fail "DLL is not in the windowsce subsystem"
for sym in wince_msvc_eh_dll_throw_error wince_msvc_eh_dll_throw_int \
           wince_msvc_eh_dll_guard_dtors; do
  grep -Fq "$sym" "$OUT_DIR/msvc-eh-dll-readobj.txt" ||
    fail "DLL does not export $sym"
done
python3 "$SCRIPT_DIR/check_ehabi.py" "$OUT_DIR/msvc_eh_dll.dll" ||
  fail "DLL EHABI tables failed check_ehabi.py"
# shellcheck disable=SC2086
"$CLANGXX" $MSVC_TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  "$OUT_DIR/msvc_eh_dll_exe.o" "$OUT_DIR/msvc_eh_stubs.o" \
  -L"$OUT_DIR" -lwince-msvc-rt "$OUT_DIR/msvc_eh_dll.lib" \
  -Wl,--entry,dll_eh_entry -Wl,--subsystem,windowsce:6.0 \
  -o "$OUT_DIR/msvc-eh-dll.exe"
"$READOBJ" --file-headers --coff-imports "$OUT_DIR/msvc-eh-dll.exe" |
  tee "$OUT_DIR/msvc-eh-dll-exe-readobj.txt"
grep -Fq "msvc_eh_dll.dll" "$OUT_DIR/msvc-eh-dll-exe-readobj.txt" ||
  fail "exe does not import from msvc_eh_dll.dll"
python3 "$SCRIPT_DIR/check_ehabi.py" "$OUT_DIR/msvc-eh-dll.exe" ||
  fail "DLL-crossing exe EHABI tables failed check_ehabi.py"

# ---- host fake verification of the personality logic -------------------
# msvc_eh.cpp and msvc_terminate.cpp host-compile
# -fno-exceptions; msvc_exception.cpp keeps exceptions on so
# its throw helpers really throw (captured by the test's fake
# __cxa_throw).
for src in msvc_eh msvc_terminate; do
  "$HOSTCXX" -std=c++17 -fno-exceptions -fno-rtti -Wall -Wextra -Werror \
    -I"$SYSROOT_DIR/crt" -c "$SYSROOT_DIR/crt/$src.cpp" \
    -o "$OUT_DIR/${src}_host.o"
done
"$HOSTCXX" -std=c++17 -Wall -Wextra -Werror \
  -I"$SYSROOT_DIR/crt" -c "$SYSROOT_DIR/crt/msvc_exception.cpp" \
  -o "$OUT_DIR/msvc_exception_host.o"
# -no-pie keeps the hand-built LSDA/TypeDescriptor addresses
# inside the 32-bit TARGET2 displacement the runtime reads.
"$HOSTCXX" -std=c++17 -no-pie -Wall -Wextra -Werror \
  -I"$SYSROOT_DIR/crt" "$SCRIPT_DIR/msvc_eh_host_test.cpp" \
  "$OUT_DIR/msvc_eh_host.o" "$OUT_DIR/msvc_terminate_host.o" \
  "$OUT_DIR/msvc_exception_host.o" -o "$OUT_DIR/msvc_eh_host_test"
"$OUT_DIR/msvc_eh_host_test" || fail "host fake verification failed"

# ---- control: default triple stays Itanium EH ---------------------------
# (The runtime headers the source includes since E3 declare
# the same std::exception surface under Itanium mangling;
# only the personality/throw generation is checked here.)
# shellcheck disable=SC2086
"$CLANGXX" $DEFAULT_TARGET -mfloat-abi=soft -nostdlibinc -nostdinc++ \
  -I"$SYSROOT_DIR/crt" \
  -c "$SRC" -o "$OUT_DIR/msvc_eh_itanium.o"
"$NM" "$OUT_DIR/msvc_eh_itanium.o" > "$OUT_DIR/msvc-eh-nm-itanium.txt"
grep -Fq '__gxx_personality_v0' "$OUT_DIR/msvc-eh-nm-itanium.txt" ||
  fail "default triple no longer uses the Itanium personality"
if grep -Fq '__wince_msvc_personality' "$OUT_DIR/msvc-eh-nm-itanium.txt"; then
  fail "default triple contaminated by WinCE MSVC personality"
fi
if grep -Fq '_CxxThrowException' "$OUT_DIR/msvc-eh-nm-itanium.txt"; then
  fail "default triple contaminated by Microsoft throw generation"
fi

echo "msvc-eh: OK"
