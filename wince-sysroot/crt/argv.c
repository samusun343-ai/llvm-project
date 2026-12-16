//===-- argv.c - GetCommandLineW -> UTF-8 argc/argv ---------------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// WinCE command lines do not reliably contain the program name (it
// depends on how CreateProcessW was called), so argv[0] is always
// synthesised from GetModuleFileNameW and the command line proper is
// split into argv[1..]. If a launcher did include a program name as the
// first token it will appear as argv[1]; that ambiguity is inherent to
// the platform and matches next-stage.md 2.2.
//
// Splitting follows the usual Windows rules: whitespace separates
// tokens, double quotes group, and backslashes are literal except
// immediately before a quote, where 2n backslashes yield n literals
// plus a quote delimiter and 2n+1 yield n literals plus a literal
// quote. No wildcard expansion (that is the shell's job on POSIX too).
//
//===----------------------------------------------------------------------===//

#include "crt_internal.h"
#include "utfconv.h"
#include "wince_api.h"

#include <stdlib.h>
#include <string.h>

#define MAX_MODULE_PATH_UNITS 1024

const char *__wince_spawn_desc_path = NULL;

/* Split a UTF-16 command line in place into tokens. The buffer is
 * rewritten (quotes/backslash escapes removed, NULs inserted) and
 * token pointers are stored into tokens[] (capacity max_tokens).
 * Returns the token count. */
static int split_command_line(uint16_t *buf, uint16_t **tokens,
                              int max_tokens) {
  int count = 0;
  uint16_t *p = buf;
  while (*p != 0) {
    while (*p == ' ' || *p == '\t')
      ++p;
    if (*p == 0)
      break;
    if (count >= max_tokens)
      break;
    uint16_t *out = p;
    tokens[count++] = out;
    int in_quotes = 0;
    while (*p != 0) {
      if (*p == '\\') {
        size_t run = 0;
        while (p[run] == '\\')
          ++run;
        if (p[run] == '"') {
          size_t i;
          for (i = 0; i < run / 2; ++i)
            *out++ = '\\';
          if (run % 2 == 1) {
            *out++ = '"'; /* escaped quote */
            p += run + 1;
          } else {
            in_quotes = !in_quotes;
            p += run + 1;
          }
          continue;
        }
        size_t i;
        for (i = 0; i < run; ++i)
          *out++ = '\\';
        p += run;
        continue;
      }
      if (*p == '"') {
        in_quotes = !in_quotes;
        ++p;
        continue;
      }
      if (!in_quotes && (*p == ' ' || *p == '\t'))
        break;
      *out++ = *p++;
    }
    if (*p != 0)
      ++p; /* skip the separator; out <= p-1 so this is safe */
    *out = 0;
  }
  return count;
}

static char *dup_utf8(const uint16_t *src) {
  size_t need = __wince_utf16_to_utf8_len(src);
  char *dst = (char *)malloc(need + 1);
  if (dst != NULL)
    __wince_utf16_to_utf8(dst, need + 1, src);
  return dst;
}

int __wince_build_argv(int *argc_out, char ***argv_out, char *module_path_utf8,
                       size_t module_path_cap) {
  /* argv[0] / module path. */
  static uint16_t module_units[MAX_MODULE_PATH_UNITS];
  DWORD got = GetModuleFileNameW(NULL, module_units, MAX_MODULE_PATH_UNITS);
  if (got == 0)
    module_units[0] = 0;
  else if (got >= MAX_MODULE_PATH_UNITS)
    module_units[MAX_MODULE_PATH_UNITS - 1] = 0;
  if (module_path_utf8 != NULL && module_path_cap > 0)
    __wince_utf16_to_utf8(module_path_utf8, module_path_cap, module_units);

  /* Command line copy (GetCommandLineW storage is OS-owned). */
  const uint16_t *cmd = GetCommandLineW();
  size_t cmd_units = 0;
  if (cmd != NULL)
    while (cmd[cmd_units] != 0)
      ++cmd_units;
  uint16_t *copy = (uint16_t *)malloc((cmd_units + 1) * sizeof(uint16_t));
  if (copy == NULL)
    return -1;
  memcpy(copy, cmd != NULL ? cmd : (const uint16_t *)"",
         (cmd_units + 1) * sizeof(uint16_t));

  /* Upper bound on tokens: one per two code units, plus argv[0]. */
  int max_tokens = (int)(cmd_units / 2) + 2;
  uint16_t **tokens =
      (uint16_t **)malloc((size_t)max_tokens * sizeof(uint16_t *));
  char **argv = (char **)malloc(((size_t)max_tokens + 2) * sizeof(char *));
  if (tokens == NULL || argv == NULL) {
    free(copy);
    free(tokens);
    free(argv);
    return -1;
  }

  int ntok = split_command_line(copy, tokens, max_tokens);
  int argc = 0;
  static const uint16_t empty_units[] = {0};
  argv[argc] = dup_utf8(module_units[0] != 0 ? module_units : empty_units);
  if (argv[argc] == NULL)
    goto oom;
  ++argc;
  for (int i = 0; i < ntok; ++i) {
    argv[argc] = dup_utf8(tokens[i]);
    if (argv[argc] == NULL)
      goto oom;
    ++argc;
  }
  /* Spawn descriptor trailer: posix_spawn appends
   * --wince-spawn-desc=<path> as the last token when the child
   * needs cwd/env/stdio setup (there is no OS channel for those
   * on CE).  Strip it from argv and hand the path to libc init. */
  if (argc > 1) {
    static const char prefix[] = "--wince-spawn-desc=";
    const char *last = argv[argc - 1];
    size_t i = 0;
    while (prefix[i] != '\0' && last[i] == prefix[i])
      ++i;
    if (prefix[i] == '\0' && last[i] != '\0') {
      __wince_spawn_desc_path = last + i;
      argv[--argc] = NULL;
    }
  }
  argv[argc] = NULL;
  free(copy);
  free(tokens);
  *argc_out = argc;
  *argv_out = argv;
  return 0;

oom:
  for (int i = 0; i < argc; ++i)
    free(argv[i]);
  free(argv);
  free(copy);
  free(tokens);
  return -1;
}
