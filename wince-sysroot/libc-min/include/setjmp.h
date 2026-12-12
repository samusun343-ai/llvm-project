/*===-- setjmp.h - WinCE minimal libc -----------------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * ARM implementation (src/exit.c): jmp_buf holds the callee-saved
 * registers r4-r11, the stack pointer and the return address.  The
 * soft-float ABI has no callee-saved FP registers to save.  Signal
 * mask is not saved (there is no asynchronous delivery to mask), so
 * sigsetjmp/siglongjmp are the same operations.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_SETJMP_H
#define _WINCE_LIBCMIN_SETJMP_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct __wince_jmp_buf {
  unsigned long __regs[16]; /* r4-r11, sp, lr, padding */
} jmp_buf[1];
typedef jmp_buf sigjmp_buf;

__attribute__((returns_twice)) int setjmp(jmp_buf env);
__attribute__((noreturn)) void longjmp(jmp_buf env, int val);
__attribute__((returns_twice)) int _setjmp(jmp_buf env);
__attribute__((noreturn)) void _longjmp(jmp_buf env, int val);
__attribute__((returns_twice)) int sigsetjmp(sigjmp_buf env, int savesigs);
__attribute__((noreturn)) void siglongjmp(sigjmp_buf env, int val);

#ifdef __cplusplus
}
#endif
#endif
