#!/bin/sh
# Assemble a WinCE sysroot from the build outputs (see README.md in
# this directory for the layout contract the clang driver expects).
#
# After this script, a user program builds with no hand-written
# link line:
#   clang   --target=armv5te-unknown-wince --sysroot=<OUT> hello.c -o hello.exe
#   clang++ --target=armv5te-unknown-wince --sysroot=<OUT> hello.cpp -o hello.exe
# (--sysroot may be omitted when <OUT> is installed as
# <toolchain-prefix>/armv5te-unknown-wince.)
#
# Which C library the sysroot carries (design/libc-migration.md
# section 9): LLVM libc is the default flavor (libc.a + libm.a
# + hdrgen-generated headers + the WinCE extension headers).
# LIBC_FLAVOR=libc-min packages libc-min instead; it remains only
# as the comparison / fallback sysroot until its final removal,
# and must be requested explicitly.  Missing inputs for the
# selected flavor are a hard error (no silent fallback).  The
# layout is identical either way, so the driver default link line
# does not change with the flavor.
#
# Which C++ ABI the sysroot carries (design/msvc-libcxx-sysroot.md
# section 3.2): the flavours are root-separated, because the
# generated libc++ __config_site differs per ABI and the headers
# cannot be shared.  CXX_FLAVOR=itanium (default) packages the
# default triple's sysroot (libc++ + libc++abi).
# CXX_FLAVOR=msvc packages the armv5te-unknown-wince-msvc
# sysroot: Microsoft-ABI libc++ + libwince-msvc-rt.a, no
# libc++abi, and LLVM libc only (no libc-min flavour there;
# the comparison sysroot exists on the Itanium side only).
# The C archives are the same inputs in both roots.  TRIPLE
# must match the flavour; a mismatch is a hard error, as is a
# missing input for the selected flavour.
#
# Re-assembling into an existing OUT first removes the known
# sysroot subtrees (include/, lib/, device/, share/) so stale
# files -- above all a previous device/ -- cannot leak into the
# new sysroot; nothing else under OUT is touched.  This is an
# internal build step for the dedicated WinCE toolchain, not a
# distribution package.
#
# Inputs (environment; defaults match the CI layout):
#   OUT         sysroot root to create            (required)
#   LIBC_FLAVOR llvm (default) | libc-min         (see above)
#   CXX_FLAVOR  itanium (default) | msvc          (see below)
#   TRIPLE      target triple                     (default: armv5te-unknown-wince;
#               armv5te-unknown-wince-msvc for CXX_FLAVOR=msvc)
#   DLLTOOL     llvm-dlltool                      (default: build/bin/llvm-dlltool)
#   AR          llvm-ar, for the empty stub libs  (default: build/bin/llvm-ar)
#   CRT_LIB     libwince-crt.a      (default: build-sysroot/libwince-crt.a)
#   MSVC_RT_LIB libwince-msvc-rt.a  (default: build-sysroot/libwince-msvc-rt.a)
#               Microsoft C++ ABI runtime, linked instead of
#               libc++abi in the CXX_FLAVOR=msvc sysroot
#   LIBC_LIB    libwince-libc-min.a (default: build-sysroot/libwince-libc-min.a)
#   LLVM_LIBC_A LLVM libc libc.a    (default: build-llvm-libc/libc/lib/libc.a)
#   LLVM_LIBM_A LLVM libc libm.a    (default: build-llvm-libc/libc/lib/libm.a)
#   LLVM_LIBC_INC generated LLVM libc headers dir
#               (default: build-llvm-libc/libc/include)
#   BUILTINS    libclang_rt.builtins archive      (required)
#   LIBUNWIND   libunwind.a                       (required)
#   LIBCXXABI   libc++abi.a                       (required for itanium)
#   LIBCXX      libc++.a                          (required; the Microsoft-ABI
#               build for CXX_FLAVOR=msvc)
#   LIBCXX_INC  generated libc++ headers dir      (default: build-runtimes/include/c++/v1;
#               build-runtimes-msvc/include/c++/v1 for msvc)
#   DEVICE_INCLUDE  generated device SDK headers dir (optional; copied
#               to <OUT>/device/include.  Device-specific, never part
#               of the public package -- see README.md.)
#
# The public part (include/, lib/) contains no device data.  The
# device/ subtree (import libraries generated from the .def files
# in this directory, plus DEVICE_INCLUDE when given) is the only
# device-specific part and can be dropped in / replaced per device
# without touching the public part.
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
: "${OUT:?set OUT to the sysroot root to create}"
TRIPLE=${TRIPLE:-armv5te-unknown-wince}
DLLTOOL=${DLLTOOL:-build/bin/llvm-dlltool}
AR=${AR:-build/bin/llvm-ar}
CRT_LIB=${CRT_LIB:-build-sysroot/libwince-crt.a}
MSVC_RT_LIB=${MSVC_RT_LIB:-build-sysroot/libwince-msvc-rt.a}
LIBC_LIB=${LIBC_LIB:-build-sysroot/libwince-libc-min.a}
LLVM_LIBC_A=${LLVM_LIBC_A:-build-llvm-libc/libc/lib/libc.a}
LLVM_LIBM_A=${LLVM_LIBM_A:-build-llvm-libc/libc/lib/libm.a}
LLVM_LIBC_INC=${LLVM_LIBC_INC:-build-llvm-libc/libc/include}
LIBC_FLAVOR=${LIBC_FLAVOR:-llvm}
CXX_FLAVOR=${CXX_FLAVOR:-itanium}
case "$CXX_FLAVOR" in
  itanium)
    LIBCXX_INC=${LIBCXX_INC:-build-runtimes/include/c++/v1}
    case "$TRIPLE" in
      *-msvc) echo "package-sysroot: CXX_FLAVOR=itanium with TRIPLE=$TRIPLE" >&2; exit 1 ;;
    esac
    : "${LIBCXXABI:?set LIBCXXABI to the libc++abi.a path}"
    ;;
  msvc)
    LIBCXX_INC=${LIBCXX_INC:-build-runtimes-msvc/include/c++/v1}
    case "$TRIPLE" in
      *-msvc) ;;
      *) echo "package-sysroot: CXX_FLAVOR=msvc needs a *-msvc TRIPLE, got: $TRIPLE" >&2; exit 1 ;;
    esac
    if [ "$LIBC_FLAVOR" != llvm ]; then
      echo "package-sysroot: CXX_FLAVOR=msvc is LLVM-libc only, got LIBC_FLAVOR=$LIBC_FLAVOR" >&2
      exit 1
    fi
    ;;
  *) echo "package-sysroot: CXX_FLAVOR must be itanium or msvc, got: $CXX_FLAVOR" >&2; exit 1 ;;
esac
: "${BUILTINS:?set BUILTINS to the compiler-rt builtins archive path}"
: "${LIBUNWIND:?set LIBUNWIND to the baremetal libunwind.a path}"
: "${LIBCXX:?set LIBCXX to the libc++.a path}"

# Fail before touching OUT if any input is missing, naming the
# variable to fix.  (Previously a missing archive surfaced as a
# bare cp error halfway through, leaving a half-built sysroot.)
need_file() { # name path
  [ -f "$2" ] || { echo "package-sysroot: no such $1: $2" >&2; exit 1; }
}
need_dir() { # name path
  [ -d "$2" ] || { echo "package-sysroot: no such $1: $2" >&2; exit 1; }
}
need_tool() { # name path -- a path with a slash must be executable;
              # a bare name is resolved through PATH by the shell.
  case "$2" in
    */*) [ -x "$2" ] || { echo "package-sysroot: $1 not executable: $2" >&2; exit 1; } ;;
  esac
}
case "$LIBC_FLAVOR" in
  llvm)
    need_file LLVM_LIBC_A "$LLVM_LIBC_A"
    need_file LLVM_LIBM_A "$LLVM_LIBM_A"
    need_dir LLVM_LIBC_INC "$LLVM_LIBC_INC"
    ;;
  libc-min)
    need_file LIBC_LIB "$LIBC_LIB"
    ;;
  *) echo "package-sysroot: LIBC_FLAVOR must be llvm or libc-min, got: $LIBC_FLAVOR" >&2; exit 1 ;;
esac
need_file CRT_LIB "$CRT_LIB"
need_file BUILTINS "$BUILTINS"
need_file LIBUNWIND "$LIBUNWIND"
if [ "$CXX_FLAVOR" = msvc ]; then
  need_file MSVC_RT_LIB "$MSVC_RT_LIB"
else
  need_file LIBCXXABI "$LIBCXXABI"
fi
need_file LIBCXX "$LIBCXX"
need_dir LIBCXX_INC "$LIBCXX_INC"
need_tool DLLTOOL "$DLLTOOL"
need_tool AR "$AR"
if [ -n "${DEVICE_INCLUDE:-}" ]; then
  need_dir DEVICE_INCLUDE "$DEVICE_INCLUDE"
fi
# Refuse an OUT that cannot be a dedicated sysroot directory: the
# cleanup below removes known subtrees under it.
case "$OUT" in
  /|.|..|"$HOME")
    echo "package-sysroot: refusing OUT=$OUT (use a dedicated directory)" >&2
    exit 1 ;;
esac

LIB_DIR="$OUT/lib/$TRIPLE"
# Drop the previous package's known subtrees (see header): a stale
# device/ or header from an earlier flavor/device must not survive
# into this package.  Only these four names under OUT are removed.
rm -rf "$OUT/include" "$OUT/lib" "$OUT/device" "$OUT/share"
# Also drop the README/MANIFEST an earlier packaging variant wrote,
# so a stale flavor claim cannot survive into this sysroot.
rm -f "$OUT/README.md" "$OUT/MANIFEST.txt"
mkdir -p "$OUT/include/c++/v1" "$LIB_DIR" \
         "$OUT/device/include" "$OUT/device/lib" "$OUT/device/def" \
         "$OUT/share/zoneinfo"
# share/zoneinfo is the public tzfile database location (IANA data,
# not device data).  It ships empty here; whoever packages a
# release drops tzfiles in, and on device they are copied to
# \Storage Card\zoneinfo (or TZDIR points at them).  POSIX TZ
# strings and the device zone work without any files.

if [ "$LIBC_FLAVOR" = llvm ]; then
  # Headers: hdrgen-generated LLVM libc headers are the public C
  # headers.  Copy only *.h (the build dir also holds .rsp/.d
  # files and CMake bookkeeping), preserving subdirectories
  # (sys/, llvm-libc-macros/).
  (cd "$LLVM_LIBC_INC" && find . -name '*.h' -print) |
  while IFS= read -r hdr; do
    mkdir -p "$OUT/include/$(dirname "$hdr")"
    cp "$LLVM_LIBC_INC/$hdr" "$OUT/include/$hdr"
  done
  # Generated headers can reference llvm-libc-types/*.h that
  # hdrgen did not emit because the owning header is not in
  # headers.txt yet (e.g. sys/types.h -> pthread_condattr_t.h
  # before the pthread stage).  Fill only the missing type
  # headers from the source tree -- they are byte-identical
  # copies of what hdrgen emits -- so the sysroot headers are
  # self-consistent at every stage.  Generated files win.
  types_src="$SCRIPT_DIR/../libc/include/llvm-libc-types"
  if [ -d "$types_src" ]; then
    mkdir -p "$OUT/include/llvm-libc-types"
    for hdr in "$types_src"/*.h; do
      base=$(basename "$hdr")
      [ -e "$OUT/include/llvm-libc-types/$base" ] ||
        cp "$hdr" "$OUT/include/llvm-libc-types/$base"
    done
  fi
  # WinCE extension headers: surface LLVM libc does not generate.
  # windows.h/io.h/direct.h/process.h/intrin.h/sal.h/uuid are
  # permanent extensions; sys/sysmacros.h is not generated yet
  # and drops off this list as headers.txt grows.
  # langinfo.h/sys/times.h became generated headers at stage L6,
  # sys/random.h at stage L7.
  # pthread.h/sched.h became generated
  # headers at stage L4 and poll.h/netdb.h/arpa/inet.h/
  # netinet/{in,tcp}.h/sys/{select,socket}.h at stage L5 (Winsock
  # constant values via wince macro headers), so the libc-min
  # copies are no longer installed in this flavor -- they would
  # collide with the generated types.  The remaining headers are
  # copied from libc-min/include so there is one source of truth
  # until then; their declarations describe the libc-min ABI,
  # which the OS layer must keep or replace together with the header.
  for hdr in windows.h io.h direct.h process.h intrin.h sal.h \
             sys/sysmacros.h uuid/uuid.h; do
    mkdir -p "$OUT/include/$(dirname "$hdr")"
    cp "$SCRIPT_DIR/libc-min/include/$hdr" "$OUT/include/$hdr"
  done
else
  # Headers: the bootstrap headers in include/ first (assert.h,
  # inttypes.h, stdint.h only exist there), then the real libc
  # headers from libc-min/include on top (they win every name
  # collision, matching the -I order of the build-*.sh scripts).
  cp "$SCRIPT_DIR"/include/*.h "$OUT/include/"
  cp -R "$SCRIPT_DIR"/libc-min/include/. "$OUT/include/"
fi
# MSVC CRT name declarations (wince/msvc_compat.h), pulled in by
# <io.h>; installed in both flavors so <io.h> behaves the same.
mkdir -p "$OUT/include/wince"
cp -R "$SCRIPT_DIR"/ext-include/wince/. "$OUT/include/wince/"
# type_info and std::exception declarations for the Microsoft
# C++ ABI flavour (libc++ <typeinfo>/<exception> are the
# Itanium ones; see the headers).
cp "$SCRIPT_DIR/crt/msvc_type_info.h" "$OUT/include/wince/"
cp "$SCRIPT_DIR/crt/msvc_exception.h" "$OUT/include/wince/"
cp -R "$LIBCXX_INC"/. "$OUT/include/c++/v1/"

# Libraries, under the canonical names the driver links by full
# path.  Whichever libc the flavor selects becomes libc.a so a
# plain -lc also works; LLVM libc additionally provides a real
# libm.a (the driver links it by full path, see README.md).
cp "$CRT_LIB"   "$LIB_DIR/libwince-crt.a"
if [ "$CXX_FLAVOR" = msvc ]; then
  cp "$MSVC_RT_LIB" "$LIB_DIR/libwince-msvc-rt.a"
fi
if [ "$LIBC_FLAVOR" = llvm ]; then
  cp "$LLVM_LIBC_A" "$LIB_DIR/libc.a"
  cp "$LLVM_LIBM_A" "$LIB_DIR/libm.a"
else
  cp "$LIBC_LIB"  "$LIB_DIR/libc.a"
fi
cp "$LIBCXX"    "$LIB_DIR/libc++.a"
if [ "$CXX_FLAVOR" = itanium ]; then
  cp "$LIBCXXABI" "$LIB_DIR/libc++abi.a"
fi
cp "$LIBUNWIND" "$LIB_DIR/libunwind.a"
cp "$BUILTINS"  "$LIB_DIR/libclang_rt.builtins.a"

# libpthread/libdl/librt are merged into libc.a; empty stub
# archives keep OSS build systems that pass -lpthread/-ldl/-lrt
# working.  (The symbols are already in the default link line.)
# libm is a stub only in the libc-min flavor; LLVM libc ships a
# real libm.a above and it must not be overwritten.
if [ "$LIBC_FLAVOR" = llvm ]; then
  stubs="pthread dl rt"
else
  stubs="m pthread dl rt"
fi
for stub in $stubs; do
  rm -f "$LIB_DIR/lib$stub.a"
  "$AR" rcs "$LIB_DIR/lib$stub.a"
done

# Device subtree: import libraries from the ordinal .def files.
# Ordinals are device data; a different device image may need
# different .def files, which is why this lives under device/ and
# not in lib/<triple>/.
cp "$SCRIPT_DIR/coredll.def" "$SCRIPT_DIR/ws2.def" "$OUT/device/def/"
"$DLLTOOL" -m arm -d "$SCRIPT_DIR/coredll.def" -l "$OUT/device/lib/coredll.lib"
"$DLLTOOL" -m arm -d "$SCRIPT_DIR/ws2.def"     -l "$OUT/device/lib/ws2.lib"
if [ -n "${DEVICE_INCLUDE:-}" ]; then
  cp -R "$DEVICE_INCLUDE"/. "$OUT/device/include/"
fi

cat > "$OUT/device/README.txt" <<'EOF'
This subtree is device-specific: generated SDK headers (include/)
and ordinal import libraries (lib/, generated from def/).  It is
not part of the public toolchain package.  Replace it wholesale
when targeting a different device image; the public part of the
sysroot (../include, ../lib) does not change.
EOF

# Verify the layout the driver links against, so a packaging
# mistake fails here instead of as a missing-file link error
# in a later build step.
if [ "$CXX_FLAVOR" = msvc ]; then
  cxx_libs="lib/$TRIPLE/libc++.a lib/$TRIPLE/libwince-msvc-rt.a"
else
  cxx_libs="lib/$TRIPLE/libc++.a lib/$TRIPLE/libc++abi.a"
fi
for f in include/stdio.h include/c++/v1/vector \
         "lib/$TRIPLE/libwince-crt.a" "lib/$TRIPLE/libc.a" \
         include/wince/msvc_type_info.h \
         include/wince/msvc_exception.h \
         "lib/$TRIPLE/libm.a" $cxx_libs \
         "lib/$TRIPLE/libunwind.a" \
         "lib/$TRIPLE/libclang_rt.builtins.a" \
         device/lib/coredll.lib device/lib/ws2.lib \
         device/def/coredll.def device/def/ws2.def; do
  [ -f "$OUT/$f" ] || {
    echo "package-sysroot: assembled sysroot is missing $f" >&2
    exit 1
  }
done

echo "sysroot assembled at $OUT (triple $TRIPLE, libc flavor $LIBC_FLAVOR, cxx flavor $CXX_FLAVOR)"
