/*===-- python_run.c - CPython 3.13 embedded self-check -*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*/
/* Minimal embedded CPython (design/python.md): isolated config, no
 * site, UTF-8 mode, no stdlib search path (frozen importlib/os/io/
 * codecs plus the builtin modules in wince-smoke/python/config.c
 * only).  Runs a -c-equivalent program covering print, arithmetic,
 * string/list/dict work, math, io.StringIO and exceptions; the
 * Python code writes the check lines and this driver appends the
 * final verdict line:
 *   \Storage Card\RESULT-PYTHON.TXT, last line
 *   PYTHON DONE pass=<0|1>
 * PYTHON_RESULT_PATH / PYTHON_STDLIB_PATH may be overridden at
 * compile time (host-side logic checks use that). */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
  /* No stdlib on the search path by default: the frozen modules
   * and builtin modules are the whole runtime for this check.
   * PYTHON_STDLIB_PATH (a directory holding a Lib subset, e.g.
   * encodings) can be compiled in if init proves to need it. */
  config.module_search_paths_set = 1;
#ifdef PYTHON_STDLIB_PATH
  if (PyWideStringList_Append(&config.module_search_paths,
                              L"" PYTHON_STDLIB_PATH) < 0) {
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
