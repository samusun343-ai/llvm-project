#!/bin/sh
# Build python-run.exe: unmodified CPython 3.13.9 (core + minimal
# builtin modules) + the python_run.c embedded self-check, linked
# against crt0 + libc (libc-min by default, LLVM libc with
# LIBC_FLAVOR=llvm) + compiler-rt builtins + coredll/ws2.
# See design/python.md for provenance, licence, the hand-written
# pyconfig.h/config.c in wince-smoke/python/, and the CI plan.
#
# The CPython sources are NOT in this repository.  CI (or a local
# checkout) fetches the pinned release archive, verifies its
# SHA-256, extracts it, builds a host CPython of the same version
# (for Programs/_freeze_module), and points these variables at
# the results:
#   PYTHON_DIR    Python-3.13.9/          (required)
#   FREEZE_MODULE host Programs/_freeze_module (required)
#
# Other inputs follow the existing build-*-run.sh convention:
#   CLANG     just-built clang with the WinCE target
#             (default: build/bin/clang)
#   DLLTOOL   llvm-dlltool from the same build
#             (default: build/bin/llvm-dlltool)
#   BUILTINS  libclang_rt.builtins archive for armv5te-unknown-wince
#             (required)
#   LIBUNWIND baremetal libunwind.a (EHABI personalities, required)
#   CRT_LIB   libwince-crt.a      (default: build-sysroot/libwince-crt.a)
#   LIBC_LIB  libwince-libc-min.a (default: build-sysroot/libwince-libc-min.a)
#   OUT_DIR   output directory    (default: build-sysroot)
#   LIBC_FLAVOR libc-min (default) | llvm -- which C library to
#             compile against and link (design/libc-migration.md
#             section 15).  llvm uses the generated headers plus
#             the WinCE extension headers (ext-include, then
#             libc-min/include for windows.h/io.h/... only, the
#             packaged-sysroot order) and links libc.a + libm.a;
#             libc-min is exactly the historical link.
#   LLVM_LIBC_A   LLVM libc archive (LIBC_FLAVOR=llvm;
#             default: build-llvm-libc/libc/lib/libc.a)
#   LLVM_LIBM_A   LLVM libm archive (LIBC_FLAVOR=llvm;
#             default: build-llvm-libc/libc/lib/libm.a)
#   LLVM_LIBC_INC generated LLVM libc headers (LIBC_FLAVOR=llvm;
#             default: build-llvm-libc/libc/include)
#   OUT_SUFFIX  appended to the output exe name(s), e.g. -llvm
#             for the parallel LLVM libc build (default: empty)
#             Objects land in OUT_DIR/python-obj either way, so
#             a parallel flavor build recompiles CPython; use a
#             separate OUT_DIR to keep both object sets.
#
# Configuration: POSIX route.  -U_WIN32 keeps CPython out of its
# MS_WINDOWS path (desktop-width windows.h, nt/_winapi modules,
# entry points this device does not have); it sees a generic POSIX
# platform over libc-min instead (posix module, dynload_shlib over
# dlopen, '/' paths, UTF-8 filesystem encoding).  __WINCE__ etc.
# stay defined.  No CPython source is patched.
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SYSROOT_DIR="$SCRIPT_DIR/../wince-sysroot"
CLANG=${CLANG:-build/bin/clang}
DLLTOOL=${DLLTOOL:-build/bin/llvm-dlltool}
CRT_LIB=${CRT_LIB:-build-sysroot/libwince-crt.a}
LIBC_LIB=${LIBC_LIB:-build-sysroot/libwince-libc-min.a}
OUT_DIR=${OUT_DIR:-build-sysroot}

# C library flavor (see header): LIBC_LIBS / LIBC_INC_FLAGS are
# the only places the two flavors differ on compile/link lines.
LIBC_FLAVOR=${LIBC_FLAVOR:-libc-min}
LLVM_LIBC_A=${LLVM_LIBC_A:-build-llvm-libc/libc/lib/libc.a}
LLVM_LIBM_A=${LLVM_LIBM_A:-build-llvm-libc/libc/lib/libm.a}
LLVM_LIBC_INC=${LLVM_LIBC_INC:-build-llvm-libc/libc/include}
OUT_SUFFIX=${OUT_SUFFIX:-}
case "$LIBC_FLAVOR" in
  libc-min)
    LIBC_LIBS="$LIBC_LIB"
    LIBC_INC_FLAGS="-I$SYSROOT_DIR/libc-min/include -I$SYSROOT_DIR/include"
    ;;
  llvm)
    [ -f "$LLVM_LIBC_A" ] || { echo "LIBC_FLAVOR=llvm: no such LLVM_LIBC_A: $LLVM_LIBC_A" >&2; exit 1; }
    [ -f "$LLVM_LIBM_A" ] || { echo "LIBC_FLAVOR=llvm: no such LLVM_LIBM_A: $LLVM_LIBM_A" >&2; exit 1; }
    [ -d "$LLVM_LIBC_INC" ] || { echo "LIBC_FLAVOR=llvm: no such LLVM_LIBC_INC: $LLVM_LIBC_INC" >&2; exit 1; }
    LIBC_LIBS="$LLVM_LIBC_A $LLVM_LIBM_A"
    LIBC_INC_FLAGS="-I$LLVM_LIBC_INC -I$SYSROOT_DIR/ext-include -I$SYSROOT_DIR/libc-min/include"
    ;;
  *) echo "LIBC_FLAVOR must be llvm or libc-min, got: $LIBC_FLAVOR" >&2; exit 1 ;;
esac
: "${BUILTINS:?set BUILTINS to the compiler-rt builtins archive path}"
: "${LIBUNWIND:?set LIBUNWIND to the baremetal libunwind.a path}"
: "${PYTHON_DIR:?set PYTHON_DIR to the extracted Python-3.13.9 tree}"
: "${FREEZE_MODULE:?set FREEZE_MODULE to the host _freeze_module binary}"

OBJ_DIR="$OUT_DIR/python-obj"
FROZEN_DIR="$OUT_DIR/python-frozen"
mkdir -p "$OBJ_DIR" "$FROZEN_DIR/frozen_modules" \
  "$FROZEN_DIR/Python/frozen_modules" "$FROZEN_DIR/frozen_encodings"

# --- frozen modules (generated, never checked in) ---
freeze() {
  # freeze <module-name> <source.py> <out.h>
  "$FREEZE_MODULE" "$1" "$2" "$3"
}
LIB="$PYTHON_DIR/Lib"
FM="$FROZEN_DIR/frozen_modules"
freeze importlib._bootstrap "$LIB/importlib/_bootstrap.py" "$FM/importlib._bootstrap.h"
freeze importlib._bootstrap_external "$LIB/importlib/_bootstrap_external.py" "$FM/importlib._bootstrap_external.h"
freeze zipimport "$LIB/zipimport.py" "$FM/zipimport.h"
freeze abc "$LIB/abc.py" "$FM/abc.h"
freeze codecs "$LIB/codecs.py" "$FM/codecs.h"
freeze io "$LIB/io.py" "$FM/io.h"
freeze _collections_abc "$LIB/_collections_abc.py" "$FM/_collections_abc.h"
freeze _sitebuiltins "$LIB/_sitebuiltins.py" "$FM/_sitebuiltins.h"
freeze genericpath "$LIB/genericpath.py" "$FM/genericpath.h"
freeze ntpath "$LIB/ntpath.py" "$FM/ntpath.h"
freeze posixpath "$LIB/posixpath.py" "$FM/posixpath.h"
freeze os "$LIB/os.py" "$FM/os.h"
freeze site "$LIB/site.py" "$FM/site.h"
freeze stat "$LIB/stat.py" "$FM/stat.h"
freeze importlib.util "$LIB/importlib/util.py" "$FM/importlib.util.h"
freeze importlib.machinery "$LIB/importlib/machinery.py" "$FM/importlib.machinery.h"
freeze runpy "$LIB/runpy.py" "$FM/runpy.h"
freeze __hello__ "$LIB/__hello__.py" "$FM/__hello__.h"
freeze __phello__ "$LIB/__phello__/__init__.py" "$FM/__phello__.h"
freeze __phello__.ham "$LIB/__phello__/ham/__init__.py" "$FM/__phello__.ham.h"
freeze __phello__.ham.eggs "$LIB/__phello__/ham/eggs.py" "$FM/__phello__.ham.eggs.h"
freeze __phello__.spam "$LIB/__phello__/spam.py" "$FM/__phello__.spam.h"
freeze frozen_only "$PYTHON_DIR/Tools/freeze/flag.py" "$FM/frozen_only.h"
freeze getpath "$PYTHON_DIR/Modules/getpath.py" \
  "$FROZEN_DIR/Python/frozen_modules/getpath.h"
# encodings subset for python_run.c (init imports encodings)
FE="$FROZEN_DIR/frozen_encodings"
freeze encodings "$LIB/encodings/__init__.py" "$FE/encodings.h"
freeze encodings.aliases "$LIB/encodings/aliases.py" "$FE/encodings.aliases.h"
freeze encodings.utf_8 "$LIB/encodings/utf_8.py" "$FE/encodings.utf_8.h"
freeze encodings.utf_8_sig "$LIB/encodings/utf_8_sig.py" "$FE/encodings.utf_8_sig.h"
freeze encodings.ascii "$LIB/encodings/ascii.py" "$FE/encodings.ascii.h"
freeze encodings.latin_1 "$LIB/encodings/latin_1.py" "$FE/encodings.latin_1.h"

TARGET="-target armv5te-unknown-wince -mfloat-abi=soft"
INCLUDES="-nostdlibinc -I$SCRIPT_DIR/python -I$FROZEN_DIR \
  -I$PYTHON_DIR/Include -I$PYTHON_DIR/Include/internal \
  $LIBC_INC_FLAGS"
DEFINES="-U_WIN32 -DPy_BUILD_CORE -DPy_BUILD_CORE_BUILTIN"

# shellcheck disable=SC2086
compile() {
  # compile <src> <obj> [extra flags...]
  src=$1; obj=$2; shift 2
  "$CLANG" $TARGET $INCLUDES $DEFINES -O2 "$@" -c "$src" -o "$obj"
}

CORE_SOURCES="
  Parser/token.c Parser/action_helpers.c Parser/parser.c \
  Parser/peg_api.c Parser/pegen.c Parser/pegen_errors.c \
  Parser/string_parser.c Parser/lexer/buffer.c Parser/lexer/lexer.c \
  Parser/lexer/state.c Parser/tokenizer/file_tokenizer.c Parser/tokenizer/readline_tokenizer.c \
  Parser/tokenizer/string_tokenizer.c Parser/tokenizer/utf8_tokenizer.c Parser/tokenizer/helpers.c \
  Parser/myreadline.c Objects/abstract.c Objects/boolobject.c \
  Objects/bytes_methods.c Objects/bytearrayobject.c Objects/bytesobject.c \
  Objects/call.c Objects/capsule.c Objects/cellobject.c \
  Objects/classobject.c Objects/codeobject.c Objects/complexobject.c \
  Objects/descrobject.c Objects/enumobject.c Objects/exceptions.c \
  Objects/genericaliasobject.c Objects/genobject.c Objects/fileobject.c \
  Objects/floatobject.c Objects/frameobject.c Objects/funcobject.c \
  Objects/iterobject.c Objects/listobject.c Objects/longobject.c \
  Objects/dictobject.c Objects/odictobject.c Objects/memoryobject.c \
  Objects/methodobject.c Objects/moduleobject.c Objects/namespaceobject.c \
  Objects/object.c Objects/obmalloc.c Objects/picklebufobject.c \
  Objects/rangeobject.c Objects/setobject.c Objects/sliceobject.c \
  Objects/structseq.c Objects/tupleobject.c Objects/typeobject.c \
  Objects/typevarobject.c Objects/unicodeobject.c Objects/unicodectype.c \
  Objects/unionobject.c Objects/weakrefobject.c Python/_warnings.c \
  Python/Python-ast.c Python/Python-tokenize.c Python/asdl.c \
  Python/assemble.c Python/ast.c Python/ast_opt.c \
  Python/ast_unparse.c Python/bltinmodule.c Python/brc.c \
  Python/ceval.c Python/codecs.c Python/compile.c \
  Python/context.c Python/critical_section.c Python/crossinterp.c \
  Python/dynamic_annotations.c Python/errors.c Python/flowgraph.c \
  Python/frame.c Python/frozenmain.c Python/future.c \
  Python/gc.c Python/gc_free_threading.c Python/gc_gil.c \
  Python/getargs.c Python/getcompiler.c Python/getcopyright.c \
  Python/getplatform.c Python/getversion.c Python/ceval_gil.c \
  Python/hamt.c Python/hashtable.c Python/import.c \
  Python/importdl.c Python/initconfig.c Python/interpconfig.c \
  Python/instrumentation.c Python/instruction_sequence.c Python/intrinsics.c \
  Python/jit.c Python/legacy_tracing.c Python/lock.c \
  Python/marshal.c Python/modsupport.c Python/mysnprintf.c \
  Python/mystrtoul.c Python/object_stack.c Python/optimizer.c \
  Python/optimizer_analysis.c Python/optimizer_symbols.c Python/parking_lot.c \
  Python/pathconfig.c Python/preconfig.c Python/pyarena.c \
  Python/pyctype.c Python/pyfpe.c Python/pyhash.c \
  Python/pylifecycle.c Python/pymath.c Python/pystate.c \
  Python/pythonrun.c Python/pytime.c Python/qsbr.c \
  Python/bootstrap_hash.c Python/specialize.c Python/structmember.c \
  Python/symtable.c Python/sysmodule.c Python/thread.c \
  Python/traceback.c Python/tracemalloc.c Python/getopt.c \
  Python/pystrcmp.c Python/pystrtod.c Python/pystrhex.c \
  Python/dtoa.c Python/formatter_unicode.c Python/fileutils.c \
  Python/suggestions.c Python/perf_trampoline.c Python/perf_jit_trampoline.c \
  Python/dynload_shlib.c Python/frozen.c Modules/gcmodule.c \
  Modules/getpath.c Modules/getbuildinfo.c
"

MINMOD_SOURCES="
  Modules/_abc.c Modules/_codecsmodule.c Modules/_collectionsmodule.c \
  Modules/_functoolsmodule.c Modules/_io/_iomodule.c Modules/_io/iobase.c \
  Modules/_io/fileio.c Modules/_io/bytesio.c Modules/_io/bufferedio.c \
  Modules/_io/textio.c Modules/_io/stringio.c Modules/_io/winconsoleio.c \
  Modules/_localemodule.c Modules/_operator.c Modules/_sre/sre.c \
  Modules/_stat.c Modules/_threadmodule.c Modules/_tracemalloc.c \
  Modules/_typingmodule.c Modules/_weakref.c Modules/atexitmodule.c \
  Modules/errnomodule.c Modules/faulthandler.c Modules/itertoolsmodule.c \
  Modules/mathmodule.c Modules/posixmodule.c Modules/timemodule.c \
  Modules/unicodedata.c Modules/_randommodule.c Modules/binascii.c \
  Modules/arraymodule.c Modules/_struct.c Modules/symtablemodule.c \
  Modules/signalmodule.c
"

OBJS=""
for rel in $CORE_SOURCES $MINMOD_SOURCES; do
  obj="$OBJ_DIR/$(echo "$rel" | tr '/' '-' | sed 's/\.c$/.o/')"
  if [ "$rel" = "Modules/getpath.c" ]; then
    # PREFIX contains a space; pass as separate quoted arguments,
    # not through an unquoted variable expansion.
    compile "$PYTHON_DIR/$rel" "$obj" \
      '-DPREFIX="/Storage Card/python"' \
      '-DEXEC_PREFIX="/Storage Card/python"' \
      '-DVERSION="3.13"' '-DVPATH=""' '-DPLATLIBDIR="lib"'
  else
    compile "$PYTHON_DIR/$rel" "$obj"
  fi
  OBJS="$OBJS $obj"
done
compile "$SCRIPT_DIR/python/config.c" "$OBJ_DIR/config.o"
compile "$SCRIPT_DIR/python_run.c" "$OBJ_DIR/python_run.o"

"$DLLTOOL" -m arm -d "$SYSROOT_DIR/coredll.def" -l "$OUT_DIR/coredll.lib"
"$DLLTOOL" -m arm -d "$SYSROOT_DIR/ws2.def" -l "$OUT_DIR/ws2.lib"

# shellcheck disable=SC2086
"$CLANG" $TARGET -nostdlib -nostartfiles -fuse-ld=lld \
  -o "$OUT_DIR/python-run$OUT_SUFFIX.exe" \
  "$OBJ_DIR/python_run.o" "$OBJ_DIR/config.o" $OBJS \
  "$CRT_LIB" $LIBC_LIBS "$LIBUNWIND" "$CRT_LIB" $LIBC_LIBS \
  "$BUILTINS" "$OUT_DIR/coredll.lib" "$OUT_DIR/ws2.lib" \
  -Wl,--entry,mainCRTStartup -Wl,--subsystem,windowsce:6.0
echo "built $OUT_DIR/python-run$OUT_SUFFIX.exe"
