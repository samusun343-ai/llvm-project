//===-- hello.c - Phase 1b hello: crt0 + libc-min self-check -----*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The first program linked against the real crt0 (mainCRTStartup) and
// the Phase 1b minimal libc, instead of the smoke tests' hand-rolled
// entry point. It self-checks the Phase 1b contract and writes the
// verdict to \Storage Card\RESULT-HELLO.TXT (the QEMU result-file
// mechanism; there is no console on WinCE):
//
//   * argc/argv: argc >= 1, argv[0] non-empty (from
//     GetModuleFileNameW), argv[argc] == NULL. Extra arguments are
//     reported but not required, since how the launcher passes a
//     command line is not yet measured.
//   * atexit order: three handlers are registered (trailer, A, B);
//     they must run B, A, trailer. B and A append their lines to the
//     result file, and the trailer (registered first, runs last)
//     appends the final pass= line, so pass=1 in the file proves
//     the whole chain ran in reverse registration order after main
//     returned.
//   * printf family: snprintf formatting compared byte-for-byte,
//     printf to stdout (OutputDebugStringW) returning its length,
//     fprintf to the result file.
//   * malloc/calloc/realloc/free: alignment, zero-fill, contents
//     preserved across realloc growth.
//   * string functions and setenv/getenv.
//   * AEABI libcalls from compiler-rt builtins: signed/unsigned
//     32- and 64-bit division on volatile inputs.
//   * file write + read-back: the result file is reopened and its
//     first line verified before main returns.
//
// The file is the verdict: the last line is
//   HELLO DONE pass=<0|1> fail_mask=0x<hex>
// A missing file or a missing trailer line is a failure (the atexit
// chain or the file layer did not run). main's return value only
// reflects the checks that ran inside main; the trailer line is
// authoritative. See build-hello.sh for the link line.
//
//===----------------------------------------------------------------------===//

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char result_path[] = "\\Storage Card\\RESULT-HELLO.TXT";

enum {
  CHK_ARGV = 1u << 0,
  CHK_ATEXIT_REG = 1u << 1,
  CHK_ATEXIT_ORDER = 1u << 2,
  CHK_PRINTF = 1u << 3,
  CHK_MALLOC = 1u << 4,
  CHK_STRING = 1u << 5,
  CHK_ENV = 1u << 6,
  CHK_DIV = 1u << 7,
  CHK_FILE = 1u << 8,
  CHK_READBACK = 1u << 9,
};

static unsigned fail_mask;
/* atexit execution sequence: B appends digit 2, A appends digit 1,
 * so correct reverse order leaves 21 for the trailer to check. */
static int atexit_seq;

static int append_line(const char *line) {
  FILE *f = fopen(result_path, "a");
  if (f == NULL)
    return -1;
  int rc = fputs(line, f);
  if (fclose(f) != 0)
    rc = EOF;
  return rc == EOF ? -1 : 0;
}

static void atexit_trailer(void) {
  if (atexit_seq != 21)
    fail_mask |= CHK_ATEXIT_ORDER;
  char line[64];
  snprintf(line, sizeof(line), "HELLO DONE pass=%d fail_mask=0x%x\n",
           fail_mask == 0 ? 1 : 0, fail_mask);
  append_line(line);
}

static void atexit_a(void) {
  atexit_seq = atexit_seq * 10 + 1;
  if (append_line("atexit_a\n") != 0)
    fail_mask |= CHK_FILE;
}

static void atexit_b(void) {
  atexit_seq = atexit_seq * 10 + 2;
  if (append_line("atexit_b\n") != 0)
    fail_mask |= CHK_FILE;
}

/* Volatile inputs so the divisions are real libcalls, not folded. */
static volatile int in_i1 = -1000000;
static volatile int in_i2 = 7;
static volatile unsigned in_u1 = 4000000000u;
static volatile unsigned in_u2 = 7u;
static volatile long long in_l1 = -5000000000LL;
static volatile long long in_l2 = 7LL;
static volatile unsigned long long in_ul1 = 10000000000ULL;
static volatile unsigned long long in_ul2 = 3ULL;

int main(int argc, char **argv) {
  /* Register first so the trailer runs last; see header comment. */
  if (atexit(atexit_trailer) != 0 || atexit(atexit_a) != 0 ||
      atexit(atexit_b) != 0)
    fail_mask |= CHK_ATEXIT_REG;

  /* --- argv ------------------------------------------------------ */
  if (argc < 1 || argv == NULL || argv[0] == NULL || argv[0][0] == '\0' ||
      argv[argc] != NULL)
    fail_mask |= CHK_ARGV;

  /* --- printf family ---------------------------------------------- */
  char fmt[64];
  int fmt_len = snprintf(fmt, sizeof(fmt), "%d|%u|%x|%s|%c|%05d", -42,
                         4000000000u, 0xdead, "str", 'Z', 17);
  if (fmt_len != (int)strlen(fmt) ||
      strcmp(fmt, "-42|4000000000|dead|str|Z|00017") != 0)
    fail_mask |= CHK_PRINTF;
  if (printf("hello from WinCE crt0+libc-min\n") != 31)
    fail_mask |= CHK_PRINTF;

  /* --- malloc ------------------------------------------------------ */
  unsigned char *p = (unsigned char *)malloc(100);
  unsigned char *z = (unsigned char *)calloc(16, 4);
  if (p == NULL || z == NULL || ((uintptr_t)p & 7u) != 0 ||
      ((uintptr_t)z & 7u) != 0) {
    fail_mask |= CHK_MALLOC;
  } else {
    for (int i = 0; i < 100; ++i)
      p[i] = (unsigned char)(i * 3 + 1);
    for (int i = 0; i < 64; ++i)
      if (z[i] != 0)
        fail_mask |= CHK_MALLOC;
    unsigned char *q = (unsigned char *)realloc(p, 1000);
    if (q == NULL) {
      fail_mask |= CHK_MALLOC;
      free(p);
    } else {
      for (int i = 0; i < 100; ++i)
        if (q[i] != (unsigned char)(i * 3 + 1))
          fail_mask |= CHK_MALLOC;
      free(q);
    }
    free(z);
    free(NULL);
  }

  /* --- string / env ------------------------------------------------- */
  char buf[32];
  strcpy(buf, "hello");
  strcat(buf, "-wince");
  if (strcmp(buf, "hello-wince") != 0 || strlen(buf) != 11 ||
      strchr(buf, '-') != buf + 5 || memcmp(buf, "hello", 5) != 0)
    fail_mask |= CHK_STRING;
  if (getenv("WINCE_HELLO_UNSET") != NULL ||
      setenv("WINCE_HELLO", "42", 1) != 0 ||
      getenv("WINCE_HELLO") == NULL ||
      strcmp(getenv("WINCE_HELLO"), "42") != 0)
    fail_mask |= CHK_ENV;

  /* --- AEABI division libcalls --------------------------------------- */
  if (in_i1 / in_i2 != -142857 || in_i1 % in_i2 != -1 ||
      in_u1 / in_u2 != 571428571u || in_l1 / in_l2 != -714285714LL ||
      in_ul1 / in_ul2 != 3333333333ULL)
    fail_mask |= CHK_DIV;

  /* --- result file ---------------------------------------------------- */
  FILE *f = fopen(result_path, "w");
  if (f == NULL)
    return 2; /* cannot report; judged as FAIL (no result file) */
  int write_ok = 1;
  write_ok &= fprintf(f, "HELLO BEGIN\n") > 0;
  write_ok &= fprintf(f, "argc=%d\n", argc) > 0;
  write_ok &= fprintf(f, "argv0=%s\n", argc >= 1 && argv[0] ? argv[0] : "") > 0;
  for (int i = 1; i < argc; ++i)
    write_ok &= fprintf(f, "argv%d=%s\n", i, argv[i]) > 0;
  write_ok &= fprintf(f, "snprintf=%s\n", fmt) > 0;
  write_ok &= fprintf(f, "fail_mask_main=0x%x\n", fail_mask) > 0;
  if (fflush(f) != 0)
    write_ok = 0;
  if (fclose(f) != 0)
    write_ok = 0;
  if (!write_ok)
    fail_mask |= CHK_FILE;

  /* --- read-back ------------------------------------------------------- */
  FILE *r = fopen(result_path, "r");
  if (r == NULL) {
    fail_mask |= CHK_READBACK;
  } else {
    char first[32];
    if (fgets(first, sizeof(first), r) == NULL ||
        strcmp(first, "HELLO BEGIN\n") != 0)
      fail_mask |= CHK_READBACK;
    if (fclose(r) != 0)
      fail_mask |= CHK_READBACK;
  }

  /* The trailer atexit handler writes the final pass= line after
   * atexit_b/atexit_a have appended theirs. */
  return fail_mask == 0 ? 0 : 1;
}
