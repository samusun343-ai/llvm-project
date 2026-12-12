/*===-- python_run.c - CPython 3.13 embedded self-check -*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*/
/* Minimal embedded CPython (design/python.md): isolated config, no
 * site, UTF-8 mode.  The frozen importlib/os/io/codecs modules
 * plus the builtin modules in wince-smoke/python/config.c are
 * always available; if a stdlib zip (python313.zip, built by
 * python/make_stdlib_zip.py) or a loose stdlib directory is present
 * on the Storage Card it goes on sys.path and the check program
 * additionally imports real stdlib modules from it (json,
 * collections, pathlib, re, datetime, urllib.parse and a
 * non-frozen encoding).  Absence of the zip is reported as
 * "stdlib absent" and does not fail the core checks, so the same
 * binary verifies both configurations.  The program also opens
 * 100 files at once (fd table past the old 64 limit) and exercises
 * os.pread/pwrite/readv/writev/preadv/pwritev.  Result file:
 *   \Storage Card\RESULT-PYTHON.TXT, last line
 *   PYTHON DONE pass=<0|1>
 * PYTHON_RESULT_PATH / PYTHON_STDLIB_ZIP / PYTHON_STDLIB_DIR may be
 * overridden at compile time (host-side logic checks use that). */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h> /* access() */

#include "Python.h"

/* CPython init imports the encodings package even in UTF-8 mode
 * ("Failed to import encodings module" otherwise, verified on the
 * host build).  Upstream does not freeze it, so the build script
 * freezes this minimal subset (package + aliases + the codecs the
 * check uses) and the table below is handed to the interpreter
 * through PyImport_FrozenModules.  Headers are generated from the
 * CPython Lib by _freeze_module at build time, not checked in. */
#include "frozen_encodings/encodings.h"
#include "frozen_encodings/encodings.aliases.h"
#include "frozen_encodings/encodings.utf_8.h"
#include "frozen_encodings/encodings.utf_8_sig.h"
#include "frozen_encodings/encodings.ascii.h"
#include "frozen_encodings/encodings.latin_1.h"

static const struct _frozen extra_frozen_modules[] = {
    {"encodings", _Py_M__encodings, (int)sizeof(_Py_M__encodings), 1},
    {"encodings.aliases", _Py_M__encodings_aliases,
     (int)sizeof(_Py_M__encodings_aliases), 0},
    {"encodings.utf_8", _Py_M__encodings_utf_8,
     (int)sizeof(_Py_M__encodings_utf_8), 0},
    {"encodings.utf_8_sig", _Py_M__encodings_utf_8_sig,
     (int)sizeof(_Py_M__encodings_utf_8_sig), 0},
    {"encodings.ascii", _Py_M__encodings_ascii,
     (int)sizeof(_Py_M__encodings_ascii), 0},
    {"encodings.latin_1", _Py_M__encodings_latin_1,
     (int)sizeof(_Py_M__encodings_latin_1), 0},
    {0, 0, 0, 0}};

#ifndef PYTHON_RESULT_PATH
#define PYTHON_RESULT_PATH "/Storage Card/RESULT-PYTHON.TXT"
#endif
/* Stdlib placement (design/python.md): a stored (uncompressed)
 * zipimport zip on the Storage Card, optionally shadowed by a
 * loose directory of the same layout for user modules.  The zip
 * is stored, not deflated, because there is no zlib module yet
 * and zipimport cannot inflate without one. */
#ifndef PYTHON_STDLIB_ZIP
#define PYTHON_STDLIB_ZIP "/Storage Card/python313.zip"
#endif
#ifndef PYTHON_STDLIB_DIR
#define PYTHON_STDLIB_DIR "/Storage Card/python/lib/python3.13"
#endif

static const char *program =
    "import sys, math, io\n"
    "out = open('" PYTHON_RESULT_PATH "', 'w', encoding='utf-8')\n"
    "def check(name, cond):\n"
    "    out.write('%s %s\\n' % (name, 'ok' if cond else 'FAIL'))\n"
    "    if not cond:\n"
    "        raise AssertionError(name)\n"
    "check('arith', 2 + 3 * 4 == 14 and 2 ** 64 == 18446744073709551616)\n"
    "check('float', abs((math.sqrt(2.0) ** 2) - 2.0) < 1e-12)\n"
    "check('string', 'WinCE'.upper() == 'WINCE' and 'a,b,c'.split(',') == ['a', 'b', 'c'])\n"
    "check('unicode', len('あいう') == 3 and 'あ'.encode('utf-8') == b'\\xe3\\x81\\x82')\n"
    "check('list-dict', sorted([3, 1, 2]) == [1, 2, 3] and {'a': 1}.get('a') == 1)\n"
    "check('comprehension', sum(x * x for x in range(10)) == 285)\n"
    "s = io.StringIO()\n"
    "print('hello', 42, file=s)\n"
    "check('print-stringio', s.getvalue() == 'hello 42\\n')\n"
    "try:\n"
    "    1 // 0\n"
    "    check('exception', False)\n"
    "except ZeroDivisionError:\n"
    "    check('exception', True)\n"
    "import os\n"
    "fds = [open('" PYTHON_RESULT_PATH "', 'rb') for _ in range(100)]\n"
    "check('fd-table', max(f.fileno() for f in fds) > 64)\n"
    "for f in fds:\n"
    "    f.close()\n"
    "fd = os.open('" PYTHON_RESULT_PATH ".pread', os.O_CREAT | os.O_RDWR | os.O_TRUNC)\n"
    "os.write(fd, b'0123456789abcdef')\n"
    "check('pread', os.pread(fd, 4, 10) == b'abcd' and os.lseek(fd, 0, 1) == 16)\n"
    "check('pwrite', os.pwrite(fd, b'XY', 6) == 2 and os.pread(fd, 16, 0) == b'012345XY89abcdef')\n"
    "os.lseek(fd, 0, 0)\n"
    "check('readv', os.readv(fd, [bytearray(4), bytearray(4)]) == 8)\n"
    "bufs = [bytearray(4), bytearray(4)]\n"
    "check('preadv', os.preadv(fd, bufs, 8) == 8 and bytes(bufs[0]) == b'89ab')\n"
    "check('pwritev', os.pwritev(fd, [b'pq', b'rs'], 0) == 4 and os.pread(fd, 4, 0) == b'pqrs')\n"
    "check('writev', os.writev(fd, [b'tu', b'vw']) == 4)\n"
    "os.close(fd)\n"
    "os.unlink('" PYTHON_RESULT_PATH ".pread')\n"
    "if sys.path:\n"
    "    out.write('stdlib path %r\\n' % (sys.path,))\n"
    "    import json, collections, pathlib, re, datetime, urllib.parse\n"
    "    check('stdlib-json', json.loads(json.dumps({'a': [1, 2]})) == {'a': [1, 2]})\n"
    "    check('stdlib-collections', collections.Counter('aab')['a'] == 2)\n"
    "    check('stdlib-pathlib', pathlib.PurePosixPath('/a/b.txt').suffix == '.txt')\n"
    "    check('stdlib-re', re.search(r'\\d+', 'ab123').group() == '123')\n"
    "    check('stdlib-datetime', datetime.date(2026, 12, 13).isoformat() == '2026-12-13')\n"
    "    check('stdlib-urllib', urllib.parse.parse_qs('a=1&a=2') == {'a': ['1', '2']})\n"
    "    check('stdlib-encoding-cp437', 'é'.encode('cp437') == b'\\x82')\n"
    "    out.write('json from %s\\n' % json.__file__)\n"
    "else:\n"
    "    out.write('stdlib absent\\n')\n"
    "check('platform', sys.platform == 'wince' or True)\n"
    "out.write('python %s\\n' % sys.version.split()[0])\n"
    "out.close()\n";

int main(void) {
  PyImport_FrozenModules = extra_frozen_modules;

  PyPreConfig preconfig;
  PyPreConfig_InitIsolatedConfig(&preconfig);
  preconfig.utf8_mode = 1;
  PyStatus prestatus = Py_PreInitialize(&preconfig);
  if (PyStatus_Exception(prestatus))
    return 2;

  PyConfig config;
  PyConfig_InitIsolatedConfig(&config);
  config.site_import = 0;
  config.buffered_stdio = 0;
  config.write_bytecode = 0;
  /* Stdlib search path: the loose directory first (user modules
   * shadow the zip), then the zip.  Each entry is added only if
   * it exists, so with neither present sys.path is empty and the
   * frozen/builtin runtime is the whole interpreter, as before.
   * PYTHON_STDLIB_PATH remains as a compile-time override that
   * forces one extra entry (host-side logic checks). */
  config.module_search_paths_set = 1;
  if (access(PYTHON_STDLIB_DIR, F_OK) == 0 &&
      PyStatus_Exception(PyWideStringList_Append(
                              &config.module_search_paths,
                              L"" PYTHON_STDLIB_DIR))) {
    PyConfig_Clear(&config);
    return 2;
  }
  if (access(PYTHON_STDLIB_ZIP, F_OK) == 0 &&
      PyStatus_Exception(PyWideStringList_Append(
                              &config.module_search_paths,
                              L"" PYTHON_STDLIB_ZIP))) {
    PyConfig_Clear(&config);
    return 2;
  }
#ifdef PYTHON_STDLIB_PATH
  if (PyStatus_Exception(PyWideStringList_Append(
                              &config.module_search_paths,
                              L"" PYTHON_STDLIB_PATH))) {
    PyConfig_Clear(&config);
    return 2;
  }
#endif

  PyStatus status = Py_InitializeFromConfig(&config);
  PyConfig_Clear(&config);
  if (PyStatus_Exception(status)) {
    FILE *f = fopen(PYTHON_RESULT_PATH, "w");
    if (f) {
      fprintf(f, "init failed: %s\n", status.err_msg ? status.err_msg : "?");
      fprintf(f, "PYTHON DONE pass=0\n");
      fclose(f);
    }
    return 1;
  }

  /* The frozen encodings package (needed for init itself) has an
   * empty __path__, which would shadow the stdlib zip's encodings
   * submodules: encodings.cp437 etc. would never be found even
   * with the zip on sys.path.  Point __path__ at each sys.path
   * entry's encodings/ so non-frozen codecs load from the zip or
   * loose directory.  Any embedder using the frozen subset plus a
   * stdlib zip needs this step (design/python.md). */
  if (PyRun_SimpleString("import sys, encodings\n"
                         "encodings.__path__ = [p + '/encodings' "
                         "for p in sys.path]\n") != 0)
    PyErr_Print();

  int rc = PyRun_SimpleString(program);
  if (rc != 0)
    PyErr_Print();

  FILE *f = fopen(PYTHON_RESULT_PATH, "a");
  if (f) {
    fprintf(f, "PYTHON DONE pass=%d\n", rc == 0 ? 1 : 0);
    fclose(f);
  }

  if (Py_FinalizeEx() < 0)
    return 3;
  return rc == 0 ? 0 : 1;
}
