#!/bin/sh
# clang-cl mode for the Microsoft C++ ABI flavour of WinCE
# (--driver-mode=cl --target=armv5te-unknown-wince-msvc).
#
# Verifies that MSVC spellings work without desktop-MSVC
# defaults leaking in:
#   * /EHs-c-, /GR, /GR-, /GS-, /MT, /MTd, /MD, /MDd, /std:c++17
#     are accepted; /MD warns (WinCE has no DLL CRT) and neither
#     _DLL nor --dependent-lib=libcmt/msvcrt/oldnames appears.
#     RTTI defaults on (stage R1); /GR- turns it fully off.
#   * /EHsc, /EHs and /GX enable C++ exceptions (stage E1,
#     EHABI transport; the runtime itself is covered by
#     build-msvc-eh.sh); /EHa (SEH) and /GS (stack protector,
#     no WinCE runtime) are rejected.  No /EH spelling stays
#     exceptions-off, matching MSVC.
#   * Microsoft mangling is produced; CL mode carries the
#     modern default MSVC compatibility version (_MSC_VER
#     1933, as desktop clang-cl -- without a version the
#     frontend disables char16_t/char32_t keywords and libc++
#     headers do not parse), and no desktop defines (_DLL,
#     _M_ARM_NT, _WIN64) appear.  The GCC-style entry point
#     still defines no _MSC_VER (build-msvc-abi-mangle.sh).
#   * /link translation: /LIBPATH:, /DEFAULTLIB:, /ENTRY:,
#     /SUBSYSTEM:windowsce and /OUT: link a real exe; /LD links
#     a DLL; /SUBSYSTEM:console is rejected.
#   * Controls: clang-cl with the default (Itanium) WinCE triple
#     is still rejected, and the default triple still mangles
#     Itanium-style.
#
# Inputs (environment, defaults match the CI layout):
#   CLANG    just-built clang (default: build/bin/clang)
#   CLANGXX  just-built clang++ (default: build/bin/clang++)
#   NM       llvm-nm from the same build (default: build/bin/llvm-nm)
#   AR       llvm-ar from the same build (default: build/bin/llvm-ar)
#   READOBJ  llvm-readobj (default: build/bin/llvm-readobj)
#   OUT_DIR  output directory (default: build-msvc-clang-cl)
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
CLANG=${CLANG:-build/bin/clang}
CLANGXX=${CLANGXX:-build/bin/clang++}
NM=${NM:-build/bin/llvm-nm}
AR=${AR:-build/bin/llvm-ar}
READOBJ=${READOBJ:-build/bin/llvm-readobj}
OUT_DIR=${OUT_DIR:-build-msvc-clang-cl}
SRC="$SCRIPT_DIR/msvc_abi_mangle.cpp"
MSVC_TARGET="--target=armv5te-unknown-wince-msvc"
DEFAULT_TARGET="--target=armv5te-unknown-wince"
# Driver spellings that have no CL form, passed through /clang:.
PASSTHRU="/clang:-mfloat-abi=soft /clang:-nostdlibinc /clang:-nostdinc++"
# The link smoke is -nostdlib (no libunwind), so its objects
# must not carry .exidx entries referencing the EHABI
# personalities.
LINK_PASSTHRU="$PASSTHRU /clang:-fno-unwind-tables"

mkdir -p "$OUT_DIR/lib"
# Absolute path for /LIBPATH: (the value is one argument).
OUT_ABS=$(CDPATH= cd -- "$OUT_DIR" && pwd)

fail() {
  echo "msvc-clang-cl: $*" >&2
  exit 1
}

# ---- compile: disabling forms + /MT accepted, MS mangling ----------
# shellcheck disable=SC2086
"$CLANG" --driver-mode=cl $MSVC_TARGET $PASSTHRU \
  /EHs-c- /GR- /GS- /MT /std:c++17 /DMSVC_ABI_EXPECTED /DALLOW_MSC_VER \
  /c "$SRC" /Fo"$OUT_DIR/cl_mangle.obj"
"$NM" "$OUT_DIR/cl_mangle.obj" | tee "$OUT_DIR/cl-nm.txt"
grep -Fq '?add@Sample@@QAAHH@Z' "$OUT_DIR/cl-nm.txt" ||
  fail "Microsoft-mangled symbol missing from clang-cl object"
for bad in '_ZN' '__cxa_' '_CxxThrowException' '??_R' '_Init_thread' \
           '__security_cookie' '__security_check_cookie'; do
  if grep -Fq "$bad" "$OUT_DIR/cl-nm.txt"; then
    fail "forbidden symbol substring present: $bad"
  fi
done

# ---- driver line: no desktop CRT/GS/EH defaults --------------------
# shellcheck disable=SC2086
"$CLANG" --driver-mode=cl $MSVC_TARGET $PASSTHRU /MT -### \
  /c "$SRC" /Fo"$OUT_DIR/unused.obj" 2> "$OUT_DIR/cl-driver.txt" || true
cat "$OUT_DIR/cl-driver.txt"
for flag in '"-D_MT"' '"-fms-compatibility"' \
            '"-fms-compatibility-version=19.33"' \
            '"-fno-sized-deallocation"' '"-fno-aligned-allocation"'; do
  grep -Fq "$flag" "$OUT_DIR/cl-driver.txt" ||
    fail "driver did not pass $flag to cc1"
done
# Threadsafe statics default on in CL mode too (stage E4);
# /Zc:threadSafeInit- opt-out is checked in
# build-msvc-init-thread.sh.
for bad in 'dependent-lib' 'libcmt' 'msvcrt' 'oldnames' '"-D_DLL"' \
           '"-stack-protector"' '"-fexceptions"' '"-fcxx-exceptions"' \
           '"-fasync-exceptions"' '"-fno-rtti"' '"-fno-rtti-data"' \
           '"-fno-threadsafe-statics"'; do
  if grep -Fq "$bad" "$OUT_DIR/cl-driver.txt"; then
    fail "desktop-MSVC default leaked into cc1 line: $bad"
  fi
done

# ---- predefined macros: WinCE set, no desktop set ------------------
# shellcheck disable=SC2086
"$CLANG" --driver-mode=cl $MSVC_TARGET $PASSTHRU /MT \
  /DALLOW_MSC_VER /E /clang:-dM "$SRC" > "$OUT_DIR/cl-defines.txt"
for def in '#define UNDER_CE' '#define _WIN32_WCE' '#define _MT' \
           '#define _M_ARM 5' '#define _MSC_VER 1933'; do
  grep -Fq "$def" "$OUT_DIR/cl-defines.txt" ||
    fail "expected predefined macro missing: $def"
done
for def in '#define _DLL' '#define _M_ARM_NT' \
           '#define _M_ARMT' '#define _WIN64'; do
  if grep -Fq "$def" "$OUT_DIR/cl-defines.txt"; then
    fail "desktop predefined macro leaked in: $def"
  fi
done

# ---- /MTd defines _DEBUG; /MD and /MDd warn, still compile ---------
for rt in /MTd /MD /MDd; do
  # shellcheck disable=SC2086
  "$CLANG" --driver-mode=cl $MSVC_TARGET $PASSTHRU "$rt" \
    /DMSVC_ABI_EXPECTED /DALLOW_MSC_VER /c "$SRC" /Fo"$OUT_DIR/cl_rt.obj" \
    2> "$OUT_DIR/cl-rt.txt"
  cat "$OUT_DIR/cl-rt.txt"
  case "$rt" in
    /MD*)
      grep -Fq "no DLL CRT" "$OUT_DIR/cl-rt.txt" ||
        fail "$rt must warn that WinCE has no DLL CRT"
      ;;
  esac
done
# shellcheck disable=SC2086
"$CLANG" --driver-mode=cl $MSVC_TARGET $PASSTHRU /MTd -### \
  /c "$SRC" /Fo"$OUT_DIR/unused.obj" 2> "$OUT_DIR/cl-driver-mtd.txt" || true
grep -Fq '"-D_DEBUG"' "$OUT_DIR/cl-driver-mtd.txt" ||
  fail "/MTd did not define _DEBUG"

# /GR is accepted and RTTI data is emitted; the /GR- compile at
# the top already proved the disabling form emits no ??_R.
# shellcheck disable=SC2086
"$CLANG" --driver-mode=cl $MSVC_TARGET $PASSTHRU \
  /EHs-c- /GR /GS- /MT /std:c++17 /DMSVC_ABI_EXPECTED /DALLOW_MSC_VER \
  /c "$SRC" /Fo"$OUT_DIR/cl_gr.obj"
"$NM" "$OUT_DIR/cl_gr.obj" > "$OUT_DIR/cl-gr-nm.txt"
grep -Fq '??_R4Shape@@6B@' "$OUT_DIR/cl-gr-nm.txt" ||
  fail "/GR did not emit RTTI data (??_R4Shape@@6B@ missing)"

# /EHsc, /EHs and /GX are accepted and reach cc1 as
# -fexceptions/-fcxx-exceptions (never -fasync-exceptions).
for opt in /EHsc /EHs /GX; do
  # shellcheck disable=SC2086
  "$CLANG" --driver-mode=cl $MSVC_TARGET $PASSTHRU "$opt" -### \
    /c "$SRC" /Fo"$OUT_DIR/unused.obj" \
    2> "$OUT_DIR/cl-driver-eh.txt" || true
  cat "$OUT_DIR/cl-driver-eh.txt"
  grep -Fq '"-fcxx-exceptions"' "$OUT_DIR/cl-driver-eh.txt" ||
    fail "$opt did not enable C++ exceptions"
  if grep -Fq '"-fasync-exceptions"' "$OUT_DIR/cl-driver-eh.txt"; then
    fail "$opt leaked -fasync-exceptions into cc1 line"
  fi
done

# ---- negative checks: /EHa (SEH) and /GS are rejected ---------------
for opt in /EHa /GS; do
  # shellcheck disable=SC2086
  if "$CLANG" --driver-mode=cl $MSVC_TARGET $PASSTHRU "$opt" \
       /c "$SRC" /Fo"$OUT_DIR/negative.obj" \
       2> "$OUT_DIR/negative.txt"; then
    fail "$opt must be rejected for armv5te-unknown-wince-msvc"
  fi
  cat "$OUT_DIR/negative.txt"
  grep -Fq "unsupported option" "$OUT_DIR/negative.txt" ||
    fail "rejection diagnostic for $opt missing"
done

# clang-cl with the default Itanium WinCE triple stays rejected:
# CL mode implies the Microsoft ABI, so the flavour must be
# named explicitly.
# shellcheck disable=SC2086
if "$CLANG" --driver-mode=cl $DEFAULT_TARGET $PASSTHRU \
     /c "$SRC" /Fo"$OUT_DIR/negative-cl.obj" \
     2> "$OUT_DIR/negative-cl.txt"; then
  fail "clang-cl mode must be rejected for the default WinCE triple"
fi
cat "$OUT_DIR/negative-cl.txt"
grep -Fq "unsupported option '--driver-mode=cl' for target" \
  "$OUT_DIR/negative-cl.txt" ||
  fail "clang-cl default-triple rejection diagnostic missing"

# ---- link: /link translation ---------------------------------------
# shellcheck disable=SC2086
"$CLANG" --driver-mode=cl $MSVC_TARGET $LINK_PASSTHRU /EHs-c- /GR- /MT \
  /c "$SCRIPT_DIR/msvc_clang_cl_entry.cpp" /Fo"$OUT_DIR/cl_entry.obj"
# shellcheck disable=SC2086
"$CLANG" --driver-mode=cl $MSVC_TARGET $LINK_PASSTHRU /EHs-c- /GR- /MT \
  /c "$SCRIPT_DIR/msvc_clang_cl_helper.cpp" /Fo"$OUT_DIR/cl_helper.obj"
"$AR" rcs "$OUT_DIR/lib/clhelper.lib" "$OUT_DIR/cl_helper.obj"

# shellcheck disable=SC2086
"$CLANG" --driver-mode=cl $MSVC_TARGET \
  /clang:-nostdlib /clang:-nostartfiles /clang:-fuse-ld=lld \
  "$OUT_DIR/cl_entry.obj" \
  /link "/LIBPATH:$OUT_ABS/lib" /DEFAULTLIB:clhelper \
        /ENTRY:cl_entry /SUBSYSTEM:windowsce \
        "/OUT:$OUT_ABS/cl_smoke.exe" /NODEFAULTLIB:libcmt
"$READOBJ" --file-headers "$OUT_DIR/cl_smoke.exe" |
  tee "$OUT_DIR/cl-exe-readobj.txt"
grep -q "Subsystem: IMAGE_SUBSYSTEM_WINDOWS_CE_GUI" \
  "$OUT_DIR/cl-exe-readobj.txt" ||
  fail "linked exe is not in the windowsce subsystem"
grep -Eq "AddressOfEntryPoint: 0x[0-9A-Fa-f]*[02468ACEace]$" \
  "$OUT_DIR/cl-exe-readobj.txt" ||
  fail "linked exe entry point is not an even (ARM-mode) address"

# /LD links a DLL (entry named explicitly; no crt in this smoke).
# shellcheck disable=SC2086
"$CLANG" --driver-mode=cl $MSVC_TARGET /LD \
  /clang:-nostdlib /clang:-nostartfiles /clang:-fuse-ld=lld \
  "$OUT_DIR/cl_entry.obj" \
  /link "/LIBPATH:$OUT_ABS/lib" /DEFAULTLIB:clhelper \
        /ENTRY:cl_entry "/OUT:$OUT_ABS/cl_smoke.dll"
"$READOBJ" --file-headers "$OUT_DIR/cl_smoke.dll" |
  tee "$OUT_DIR/cl-dll-readobj.txt"
grep -q "IMAGE_FILE_DLL" "$OUT_DIR/cl-dll-readobj.txt" ||
  fail "/LD output is not marked as a DLL"

# Desktop subsystem values are rejected, not silently mapped.
# shellcheck disable=SC2086
if "$CLANG" --driver-mode=cl $MSVC_TARGET \
     /clang:-nostdlib /clang:-nostartfiles /clang:-fuse-ld=lld \
     "$OUT_DIR/cl_entry.obj" \
     /link /ENTRY:cl_entry /SUBSYSTEM:console \
           "/OUT:$OUT_ABS/cl_bad.exe" \
     2> "$OUT_DIR/negative-subsystem.txt"; then
  fail "/SUBSYSTEM:console must be rejected for WinCE"
fi
cat "$OUT_DIR/negative-subsystem.txt"
grep -Fq "unsupported option '/SUBSYSTEM:console'" \
  "$OUT_DIR/negative-subsystem.txt" ||
  fail "/SUBSYSTEM:console rejection diagnostic missing"

# ---- control: default triple stays Itanium --------------------------
"$CLANGXX" $DEFAULT_TARGET -mfloat-abi=soft -nostdlibinc -nostdinc++ \
  -c "$SRC" -o "$OUT_DIR/cl_control_itanium.o"
"$NM" "$OUT_DIR/cl_control_itanium.o" > "$OUT_DIR/cl-nm-itanium.txt"
grep -Fq '_ZN6Sample3addEi' "$OUT_DIR/cl-nm-itanium.txt" ||
  fail "default triple no longer produces Itanium mangling"
if grep -Fq '?add@Sample@@QAAHH@Z' "$OUT_DIR/cl-nm-itanium.txt"; then
  fail "default triple contaminated by Microsoft mangling"
fi

echo "msvc-clang-cl: OK"
