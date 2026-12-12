/*===-- oss_lua_run.c - Lua self-check ----------------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Lua 5.4.7 (unmodified upstream sources, fetched by CI; see
 * design/oss.md) built with LUA_USE_POSIX + LUA_USE_DLOPEN against
 * libc-min.  Runs scripts through the C API: arithmetic/recursion,
 * string/table/math libraries, coroutines, error handling through
 * pcall (the setjmp/longjmp path in libc-min), and io file access
 * on the storage card.
 *
 * Verdict in \Storage Card\RESULT-OSS-LUA.TXT, last line:
 *   OSS-LUA DONE pass=<0|1> fail_mask=0x<hex>
 *
 *===----------------------------------------------------------------------===*/

#include <stdio.h>
#include <string.h>

#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

#ifndef OSS_RESULT_PATH
#define OSS_RESULT_PATH "\\Storage Card\\RESULT-OSS-LUA.TXT"
#endif
#ifndef OSS_LUA_FILE
#define OSS_LUA_FILE "/Storage Card/oss-lua-test.txt"
#endif

enum {
  CHK_SCRIPT = 1u << 0,
  CHK_LIBS = 1u << 1,
  CHK_COROUTINE = 1u << 2,
  CHK_ERROR = 1u << 3,
  CHK_IO = 1u << 4,
};

static FILE *out;
static unsigned fail_mask;

static void check(unsigned bit, const char *name, int ok) {
  fprintf(out, "OSS-LUA %s %s\n", name, ok ? "ok" : "FAIL");
  fflush(out);
  if (!ok)
    fail_mask |= bit;
}

/* Run a chunk that must return one integer; compare it. */
static int run_int(lua_State *L, const char *code, lua_Integer want) {
  if (luaL_dostring(L, code) != LUA_OK) {
    fprintf(out, "OSS-LUA script error: %s\n", lua_tostring(L, -1));
    lua_pop(L, 1);
    return 0;
  }
  int ok = lua_isinteger(L, -1) && lua_tointeger(L, -1) == want;
  lua_pop(L, 1);
  return ok;
}

int main(void) {
  out = fopen(OSS_RESULT_PATH, "w");
  if (out == NULL)
    return 1;
  fprintf(out, "OSS-LUA version %s\n", LUA_RELEASE);

  lua_State *L = luaL_newstate();
  if (L == NULL) {
    fprintf(out, "OSS-LUA DONE pass=0 fail_mask=0x%x\n", 0x1fu);
    fclose(out);
    return 1;
  }
  luaL_openlibs(L);

  check(CHK_SCRIPT, "fib-recursion",
        run_int(L,
                "local function fib(n) if n < 2 then return n end "
                "return fib(n-1) + fib(n-2) end return fib(20)",
                6765));
  check(CHK_LIBS, "string-table-math",
        run_int(L,
                "local t = {} for i = 1, 100 do t[i] = i end "
                "table.sort(t, function(a, b) return a > b end) "
                "local s = string.format('%d-%s', t[1], "
                "string.upper('lua')) "
                "return (s == '100-LUA' and math.floor(math.sqrt(144)) "
                "== 12 and utf8.len('abc') == 3) and 1 or 0",
                1));
  check(CHK_COROUTINE, "coroutine",
        run_int(L,
                "local co = coroutine.create(function(a) "
                "local b = coroutine.yield(a + 1) return b + 1 end) "
                "local _, x = coroutine.resume(co, 40) "
                "local _, y = coroutine.resume(co, x) return y",
                42));

  /* Error path: pcall must catch error() (setjmp/longjmp) and the
   * state must stay usable afterwards. */
  int ok = luaL_dostring(L, "local ok, err = pcall(function() "
                            "error('boom') end) "
                            "return (not ok and "
                            "string.find(err, 'boom')) and 1 or 0") ==
               LUA_OK &&
           lua_tointeger(L, -1) == 1;
  lua_pop(L, 1);
  ok = ok && run_int(L, "return 7 * 6", 42);
  check(CHK_ERROR, "pcall-error", ok);

  char code[512];
  snprintf(code, sizeof(code),
           "local f = assert(io.open('%s', 'w')) "
           "f:write('lua-io-ok\\n') f:close() "
           "local g = assert(io.open('%s', 'r')) "
           "local line = g:read('l') g:close() "
           "os.remove('%s') "
           "return line == 'lua-io-ok' and 1 or 0",
           OSS_LUA_FILE, OSS_LUA_FILE, OSS_LUA_FILE);
  check(CHK_IO, "io-file", run_int(L, code, 1));

  lua_close(L);
  fprintf(out, "OSS-LUA DONE pass=%d fail_mask=0x%x\n", fail_mask == 0,
          fail_mask);
  fclose(out);
  return fail_mask == 0 ? 0 : 1;
}
