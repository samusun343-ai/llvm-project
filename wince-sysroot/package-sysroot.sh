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
# Inputs (environment; defaults match the CI layout):
#   OUT         sysroot root to create            (required)
#   TRIPLE      target triple                     (default: armv5te-unknown-wince)
#   DLLTOOL     llvm-dlltool                      (default: build/bin/llvm-dlltool)
#   AR          llvm-ar, for the empty stub libs  (default: build/bin/llvm-ar)
#   CRT_LIB     libwince-crt.a      (default: build-sysroot/libwince-crt.a)
#   LIBC_LIB    libwince-libc-min.a (default: build-sysroot/libwince-libc-min.a)
#   BUILTINS    libclang_rt.builtins archive      (required)
#   LIBUNWIND   libunwind.a                       (required)
#   LIBCXXABI   libc++abi.a                       (required)
#   LIBCXX      libc++.a                          (required)
#   LIBCXX_INC  generated libc++ headers dir      (default: build-runtimes/include/c++/v1)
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
LIBC_LIB=${LIBC_LIB:-build-sysroot/libwince-libc-min.a}
LIBCXX_INC=${LIBCXX_INC:-build-runtimes/include/c++/v1}
: "${BUILTINS:?set BUILTINS to the compiler-rt builtins archive path}"
: "${LIBUNWIND:?set LIBUNWIND to the baremetal libunwind.a path}"
: "${LIBCXXABI:?set LIBCXXABI to the libc++abi.a path}"
: "${LIBCXX:?set LIBCXX to the libc++.a path}"

LIB_DIR="$OUT/lib/$TRIPLE"
mkdir -p "$OUT/include/c++/v1" "$LIB_DIR" \
         "$OUT/device/include" "$OUT/device/lib" "$OUT/device/def" \
         "$OUT/share/zoneinfo"
# share/zoneinfo is the public tzfile database location (IANA data,
# not device data).  It ships empty here; whoever packages a
# release drops tzfiles in, and on device they are copied to
# \Storage Card\zoneinfo (or TZDIR points at them).  POSIX TZ
# strings and the device zone work without any files.

# Headers: the bootstrap headers in include/ first (assert.h,
# inttypes.h, stdint.h only exist there), then the real libc
# headers from libc-min/include on top (they win every name
# collision, matching the -I order of the build-*.sh scripts).
cp "$SCRIPT_DIR"/include/*.h "$OUT/include/"
cp -R "$SCRIPT_DIR"/libc-min/include/. "$OUT/include/"
cp -R "$LIBCXX_INC"/. "$OUT/include/c++/v1/"

# Libraries, under the canonical names the driver links by full
# path.  libc-min becomes libc.a so a plain -lc also works.
cp "$CRT_LIB"   "$LIB_DIR/libwince-crt.a"
cp "$LIBC_LIB"  "$LIB_DIR/libc.a"
cp "$LIBCXX"    "$LIB_DIR/libc++.a"
cp "$LIBCXXABI" "$LIB_DIR/libc++abi.a"
cp "$LIBUNWIND" "$LIB_DIR/libunwind.a"
cp "$BUILTINS"  "$LIB_DIR/libclang_rt.builtins.a"

# libm/libpthread/libdl/librt are merged into libc.a; empty stub
# archives keep OSS build systems that pass -lm/-lpthread/-ldl/-lrt
# working.  (The symbols are already in the default link line.)
for stub in m pthread dl rt; do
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

echo "sysroot assembled at $OUT (triple $TRIPLE)"
