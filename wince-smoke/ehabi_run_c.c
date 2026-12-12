/*===-- ehabi_run_c.c - C frame for the EHABI throw/catch check -*- C -*-===*
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*
 *
 * Plain C frames that a C++ exception must unwind through in
 * ehabi_run.cpp.  This TU must be compiled with -funwind-tables
 * (the WinCE driver default is synchronous unwind tables; the build
 * script passes the flag explicitly) so ehabi_c_call gets an .exidx
 * entry with a compact-model personality (__aeabi_unwind_cpp_pr0/1/2
 * from libunwind).  Without it the frame would be cantunwind and the
 * throw/catch check would terminate instead of catching.
 *
 *===----------------------------------------------------------------------===*/

volatile int ehabi_run_c_sink;

__attribute__((noinline)) int ehabi_c_leaf(int x) { return x + 1; }

__attribute__((noinline)) int ehabi_c_call(int (*cb)(int), int arg) {
  /* A real frame with saved registers and a stack buffer, so the
   * unwinder has state to restore while passing through. */
  int buf[8];
  for (int i = 0; i < 8; i++)
    buf[i] = arg + i;
  ehabi_run_c_sink = buf[7];
  int rc = cb(arg);
  ehabi_run_c_sink = buf[0] + rc;
  return rc;
}
