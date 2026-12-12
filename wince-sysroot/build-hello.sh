#!/bin/sh
# Build hello.exe: hello.c + crt0 + libc-min + compiler-rt builtins
# + coredll import library (Phase 1b "hello link").
#
# Inputs (environment, with defaults for the CI layout where this
# script runs from the repository root after the crt/libc-min compile
# check and the builtins build):
#   CLANG     just-built clang with the WinCE target
#             (default: build/bin/clang)
#   DLLTOOL   llvm-dlltool from the same build
#             (default: build/bin/llvm-dlltool)
#   BUILTINS  libclang_rt.builtins archive for armv5te-unknown-wince
#             (required; CI records its path in builtins-archive.txt)
#   CRT_LIB   libwince-crt.a      (default: build-sysroot/libwince-crt.a)
#   LIBC_LIB  libwince-libc-min.a (default: build-sysroot/libwince-libc-min.a)
#   OUT_DIR   output directory    (default: build-sysroot)
#
# The coredll import library is generated from coredll.def with
# llvm-dlltool. Passing the .def directly to the linker does NOT
# work: lld-link /def: (and the MinGW driver, which forwards .def
# inputs as -def:) treats it as the export list of the output file,
# so the coredll symbols stay undefined -- verified with host
# lld-link. (lld-link /def:coredll.def /machine:arm
# /implib:coredll.lib with no input files also generates an import
# library, but llvm-dlltool is already built and used by the smoke
# tests, so it is the one used here.)
#
# crt/ehabi_personality_stub.c is linked explicitly and temporarily:
# EHABI .exidx entries can reference __aeabi_unwind_cpp_pr0/1/2,
# whose real provider (libunwind, Phase 1d-4) does not exist yet.
# Drop it from this link line when libunwind lands.
#
# Archive order: crt and libc-min reference each other (crt's argv
# uses malloc; libc-min's file layer uses crt's UTF conversion), so
# both archives appear twice. Builtins come after them (emutls/atomic
# reference malloc/atexit/critical sections), and the coredll import
# library last.
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
CLANG=${CLANG:-build/bin/clang}
DLLTOOL=${DLLTOOL:-build/bin/llvm-dlltool}
CRT_LIB=${CRT_LIB:-build-sysroot/libwince-crt.a}
LIBC_LIB=${LIBC_LIB:-build-sysroot/libwince-libc-min.a}
OUT_DIR=${OUT_DIR:-build-sysroot}
: "${BUILTINS:?set BUILTINS to the compiler-rt builtins archive path}"

mkdir -p "$OUT_DIR"

TARGET="-target armv5te-unknown-wince -mfloat-abi=soft"
INCLUDES="-nostdlibinc -I$SCRIPT_DIR/libc-min/include -I$SCRIPT_DIR/include"

# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -fno-builtin -Wall -Wextra \
  -c "$SCRIPT_DIR/hello.c" -o "$OUT_DIR/hello.o"
# shellcheck disable=SC2086
"$CLANG" $TARGET $INCLUDES -fno-builtin -Wall -Wextra \
  -c "$SCRIPT_DIR/crt/ehabi_personality_stub.c" \
  -o "$OUT_DIR/ehabi_personality_stub.o"

"$DLLTOOL" -m arm -d "$SCRIPT_DIR/coredll.def" -l "$OUT_DIR/coredll.lib"

# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/hello.exe" \
  "$OUT_DIR/hello.o" "$OUT_DIR/ehabi_personality_stub.o" \
  "$CRT_LIB" "$LIBC_LIB" "$CRT_LIB" "$LIBC_LIB" \
  "$BUILTINS" "$OUT_DIR/coredll.lib" \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0

echo "built $OUT_DIR/hello.exe"
