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
# section 9): LIBC_FLAVOR=llvm packages LLVM libc (libc.a + libm.a
# + hdrgen-generated headers + the WinCE extension headers);
# LIBC_FLAVOR=libc-min packages libc-min exactly as before and is
# the comparison / fallback sysroot.  The default is llvm when
# LLVM_LIBC_A is given, otherwise libc-min with a warning, so an
# existing caller that does not pass the LLVM libc inputs keeps
# working until it opts in; setting LIBC_FLAVOR=llvm explicitly
# makes missing LLVM libc inputs a hard error.  The layout is
# identical either way, so the driver default link line does not
# change with the flavor.
#
# Inputs (environment; defaults match the CI layout):
#   OUT         sysroot root to create            (required)
#   LIBC_FLAVOR llvm | libc-min                   (see above)
#   TRIPLE      target triple                     (default: armv5te-unknown-wince)
#   DLLTOOL     llvm-dlltool                      (default: build/bin/llvm-dlltool)
#   AR          llvm-ar, for the empty stub libs  (default: build/bin/llvm-ar)
#   CRT_LIB     libwince-crt.a      (default: build-sysroot/libwince-crt.a)
#   LIBC_LIB    libwince-libc-min.a (default: build-sysroot/libwince-libc-min.a)
#   LLVM_LIBC_A LLVM libc libc.a    (default: build-llvm-libc/libc/lib/libc.a)
#   LLVM_LIBM_A LLVM libc libm.a    (default: build-llvm-libc/libc/lib/libm.a)
#   LLVM_LIBC_INC generated LLVM libc headers dir
#               (default: build-llvm-libc/libc/include)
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
LLVM_LIBC_A=${LLVM_LIBC_A:-}
LLVM_LIBM_A=${LLVM_LIBM_A:-build-llvm-libc/libc/lib/libm.a}
LLVM_LIBC_INC=${LLVM_LIBC_INC:-build-llvm-libc/libc/include}
if [ -z "${LIBC_FLAVOR:-}" ]; then
  if [ -n "$LLVM_LIBC_A" ]; then
    LIBC_FLAVOR=llvm
  else
    LIBC_FLAVOR=libc-min
    echo "package-sysroot: WARNING: LLVM_LIBC_A not set, packaging" \
         "libc-min sysroot (set LIBC_FLAVOR=llvm to require LLVM libc)" >&2
  fi
fi
case "$LIBC_FLAVOR" in
  llvm)
    : "${LLVM_LIBC_A:?LIBC_FLAVOR=llvm needs LLVM_LIBC_A (LLVM libc libc.a)}"
    [ -f "$LLVM_LIBC_A" ] || { echo "package-sysroot: no such LLVM_LIBC_A: $LLVM_LIBC_A" >&2; exit 1; }
    [ -f "$LLVM_LIBM_A" ] || { echo "package-sysroot: no such LLVM_LIBM_A: $LLVM_LIBM_A" >&2; exit 1; }
    [ -d "$LLVM_LIBC_INC" ] || { echo "package-sysroot: no such LLVM_LIBC_INC: $LLVM_LIBC_INC" >&2; exit 1; }
    ;;
  libc-min) ;;
  *) echo "package-sysroot: LIBC_FLAVOR must be llvm or libc-min, got: $LIBC_FLAVOR" >&2; exit 1 ;;
esac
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
  # permanent extensions; poll.h/netdb.h/langinfo.h/arpa/netinet/
  # sys/{random,select,socket,sysmacros,times}.h are not generated
  # yet (migration stages L5/L6) and drop off this list as
  # headers.txt grows.  pthread.h/sched.h became generated headers
  # at stage L4 (their WinCE types keep the libc-min ABI), so the
  # libc-min copies are no longer installed in this flavor -- they
  # would collide with the generated types.  The remaining headers
  # are copied from libc-min/include so there is one source of
  # truth until then; their declarations describe the libc-min ABI,
  # which the OS layer must keep or replace together with the header.
  for hdr in windows.h io.h direct.h process.h intrin.h sal.h \
             langinfo.h netdb.h poll.h \
             arpa/inet.h netinet/in.h netinet/tcp.h \
             sys/random.h sys/select.h sys/socket.h \
             sys/sysmacros.h sys/times.h uuid/uuid.h; do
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
cp -R "$LIBCXX_INC"/. "$OUT/include/c++/v1/"

# Libraries, under the canonical names the driver links by full
# path.  Whichever libc the flavor selects becomes libc.a so a
# plain -lc also works; LLVM libc additionally provides a real
# libm.a (the driver links it by full path, see README.md).
cp "$CRT_LIB"   "$LIB_DIR/libwince-crt.a"
if [ "$LIBC_FLAVOR" = llvm ]; then
  cp "$LLVM_LIBC_A" "$LIB_DIR/libc.a"
  cp "$LLVM_LIBM_A" "$LIB_DIR/libm.a"
else
  cp "$LIBC_LIB"  "$LIB_DIR/libc.a"
fi
cp "$LIBCXX"    "$LIB_DIR/libc++.a"
cp "$LIBCXXABI" "$LIB_DIR/libc++abi.a"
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

echo "sysroot assembled at $OUT (triple $TRIPLE, libc flavor $LIBC_FLAVOR)"
