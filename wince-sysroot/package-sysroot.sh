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
# The C library is LLVM libc (libc.a + libm.a + hdrgen-generated
# headers + the WinCE extension headers); libc-min is removed.
# Missing inputs are a hard error (no silent fallback).
#
# Which C++ ABI the sysroot carries (design/msvc-libcxx-sysroot.md
# section 3.2): the flavours are root-separated, because the
# generated libc++ __config_site differs per ABI and the headers
# cannot be shared.  CXX_FLAVOR=itanium (default) packages the
# default triple's sysroot (libc++ + libc++abi).
# CXX_FLAVOR=msvc packages the armv5te-unknown-wince-msvc
# sysroot: Microsoft-ABI libc++ + libwince-msvc-rt.a, no
# libc++abi.  The C archives are the same inputs in both roots.
# TRIPLE must match the flavour; a mismatch is a hard error, as
# is a missing input.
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
#   CXX_FLAVOR  itanium (default) | msvc          (see below)
#   TRIPLE      target triple                     (default: armv5te-unknown-wince;
#               armv5te-unknown-wince-msvc for CXX_FLAVOR=msvc)
#   DLLTOOL     llvm-dlltool                      (default: build/bin/llvm-dlltool)
#   AR          llvm-ar, for the empty stub libs  (default: build/bin/llvm-ar)
#   CRT_LIB     libwince-crt.a      (default: build-sysroot/libwince-crt.a)
#   MSVC_RT_LIB libwince-msvc-rt.a  (default: build-sysroot/libwince-msvc-rt.a)
#               Microsoft C++ ABI runtime, linked instead of
#               libc++abi in the CXX_FLAVOR=msvc sysroot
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
#   DEVICE_LIB_DIR  generated device import-library dir (optional;
#               every <module>.lib there is aliased into
#               device/lib as lib<module>.a, the CeGCC/GNU name
#               form, so Makefiles that name the file directly
#               work.  The ordinal binding is unchanged.)
#   W32API_DIR  w32api checkout (optional; its include/ is copied
#               to <OUT>/w32api/include, minus the desktop-only
#               GL/ddk/directx/gdiplus subtrees, with README.w32api
#               and NOTICE.  Public-domain CeGCC-compat headers;
#               deliberately NOT merged into include/, where
#               windows.h would shadow the minimal sysroot one.
#               Use via -I<OUT>/w32api/include or the
#               arm-mingw32ce-gcc wrapper, and only together with
#               generated-kit libraries, never kit headers.)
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
LLVM_LIBC_A=${LLVM_LIBC_A:-build-llvm-libc/libc/lib/libc.a}
LLVM_LIBM_A=${LLVM_LIBM_A:-build-llvm-libc/libc/lib/libm.a}
LLVM_LIBC_INC=${LLVM_LIBC_INC:-build-llvm-libc/libc/include}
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
need_file LLVM_LIBC_A "$LLVM_LIBC_A"
need_file LLVM_LIBM_A "$LLVM_LIBM_A"
need_dir LLVM_LIBC_INC "$LLVM_LIBC_INC"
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
# constant values via wince macro headers).  The remaining
# headers are
# copied from ext-include/ (their permanent home since libc-min
# was removed); their declarations describe the OS-layer ABI,
# which must be kept or replaced together with the header.
# Copy the whole ext-include tree (every *.h, preserving
# subdirectories): the permanent extensions above plus the
# POSIX-completion headers (aio.h, mqueue.h, sys/{event,mount,
# clone,namespace,fanotify}.h, linux/{bpf,io_uring,landlock,
# perf_event,ptrace,seccomp}.h, wince/fork_broker.h) and the
# MSVC CRT name declarations (wince/msvc_compat.h, pulled in by
# <io.h>).  No name here collides with a hdrgen-generated header
# (headers.txt): the generated set has sys/ptrace.h, this tree
# only linux/ptrace.h, and aio/mqueue/sys-event/mount/clone/
# namespace/fanotify/linux-* have no generated counterpart, so
# copying after the generated headers overwrites nothing.
(cd "$SCRIPT_DIR/ext-include" && find . -name '*.h' -print) |
while IFS= read -r hdr; do
  mkdir -p "$OUT/include/$(dirname "$hdr")"
  cp "$SCRIPT_DIR/ext-include/$hdr" "$OUT/include/$hdr"
done
# type_info and std::exception declarations for the Microsoft
# C++ ABI flavour (libc++ <typeinfo>/<exception> are the
# Itanium ones; see the headers).
mkdir -p "$OUT/include/wince"
cp "$SCRIPT_DIR/crt/msvc_type_info.h" "$OUT/include/wince/"
cp "$SCRIPT_DIR/crt/msvc_exception.h" "$OUT/include/wince/"
cp -R "$LIBCXX_INC"/. "$OUT/include/c++/v1/"

# Libraries, under the canonical names the driver links by full
# path.  LLVM libc becomes libc.a so a plain -lc also works, and
# provides a real libm.a (the driver links it by full path, see
# README.md).
cp "$CRT_LIB"   "$LIB_DIR/libwince-crt.a"
if [ "$CXX_FLAVOR" = msvc ]; then
  cp "$MSVC_RT_LIB" "$LIB_DIR/libwince-msvc-rt.a"
fi
cp "$LLVM_LIBC_A" "$LIB_DIR/libc.a"
cp "$LLVM_LIBM_A" "$LIB_DIR/libm.a"
cp "$LIBCXX"    "$LIB_DIR/libc++.a"
if [ "$CXX_FLAVOR" = itanium ]; then
  cp "$LIBCXXABI" "$LIB_DIR/libc++abi.a"
fi
cp "$LIBUNWIND" "$LIB_DIR/libunwind.a"
cp "$BUILTINS"  "$LIB_DIR/libclang_rt.builtins.a"

# libpthread/libdl/librt are merged into libc.a; empty stub
# archives keep OSS build systems that pass -lpthread/-ldl/-lrt
# working.  (The symbols are already in the default link line.)
# LLVM libc ships a real libm.a above; it must not be stubbed.
stubs="pthread dl rt"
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
# CeGCC/GNU import-library name aliases (lib<name>.a).  -l<name>
# already resolves <name>.lib through LLD; these copies are for
# build systems that name the file, and for the desktop spellings
# CeGCC-era code should not use but often does (-lws2_32,
# -luser32/-lgdi32/-lkernel32 all live in coredll on WinCE).
cp "$OUT/device/lib/coredll.lib" "$OUT/device/lib/libcoredll.a"
cp "$OUT/device/lib/ws2.lib"     "$OUT/device/lib/libws2.a"
cp "$OUT/device/lib/ws2.lib"     "$OUT/device/lib/libws2_32.a"
for alias in user32 gdi32 kernel32 advapi32; do
  cp "$OUT/device/lib/coredll.lib" "$OUT/device/lib/lib$alias.a"
done
if [ -n "${DEVICE_LIB_DIR:-}" ]; then
  [ -d "$DEVICE_LIB_DIR" ] || {
    echo "package-sysroot: no such DEVICE_LIB_DIR: $DEVICE_LIB_DIR" >&2
    exit 1
  }
  for lib in "$DEVICE_LIB_DIR"/*.lib; do
    [ -e "$lib" ] || continue
    base=$(basename "$lib" .lib)
    cp "$lib" "$OUT/device/lib/lib$base.a"
  done
fi
# Optional w32api (CeGCC-compat) headers, kept in their own
# subtree so they never shadow the sysroot windows.h by default.
rm -rf "$OUT/w32api"
if [ -n "${W32API_DIR:-}" ]; then
  [ -d "$W32API_DIR/include" ] || {
    echo "package-sysroot: no such W32API_DIR/include: $W32API_DIR" >&2
    exit 1
  }
  mkdir -p "$OUT/w32api/include"
  cp -R "$W32API_DIR/include"/. "$OUT/w32api/include/"
  # Desktop-only subtrees; GL also carries the Mesa/SGI license
  # exceptions, which stay out of the bundle entirely.
  rm -rf "$OUT/w32api/include/GL" "$OUT/w32api/include/ddk" \
         "$OUT/w32api/include/directx" "$OUT/w32api/include/gdiplus"
  for f in README.w32api NOTICE README.md; do
    [ -f "$W32API_DIR/$f" ] && cp "$W32API_DIR/$f" "$OUT/w32api/"
  done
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
         include/aio.h include/mqueue.h include/sys/event.h \
         include/sys/mount.h include/sys/clone.h \
         include/sys/namespace.h include/sys/fanotify.h \
         include/linux/bpf.h include/linux/io_uring.h \
         include/linux/landlock.h include/linux/perf_event.h \
         include/linux/ptrace.h include/linux/seccomp.h \
         include/wince/fork_broker.h \
         include/wince/msvc_type_info.h \
         include/wince/msvc_exception.h \
         "lib/$TRIPLE/libm.a" $cxx_libs \
         "lib/$TRIPLE/libunwind.a" \
         "lib/$TRIPLE/libclang_rt.builtins.a" \
         device/lib/coredll.lib device/lib/ws2.lib \
         device/lib/libcoredll.a device/lib/libws2_32.a \
         device/def/coredll.def device/def/ws2.def; do
  [ -f "$OUT/$f" ] || {
    echo "package-sysroot: assembled sysroot is missing $f" >&2
    exit 1
  }
done

echo "sysroot assembled at $OUT (triple $TRIPLE, cxx flavor $CXX_FLAVOR)"
