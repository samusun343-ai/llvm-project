/*===-- intrin.h - WinCE minimal libc (MSVC-compat surface) -------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * The small MSVC intrinsic surface that makes sense on ARMv5TE:
 * interlocked operations, rotate, compiler barriers,
 * __debugbreak, __nop and the _byteswap_* declarations.
 * x86-only intrinsics (__rdtsc, SSE, port I/O) are not declared.
 *
 * With -fms-extensions (the WinCE driver default) clang already
 * provides _rotl/_Interlocked* as builtins; defining them is an
 * error in C++, so this header only declares them then.  Without
 * MS extensions it provides inline definitions over __atomic
 * builtins (ARMv5 has no LDREX/STREX, so these lower to
 * compiler-rt lock-based __atomic_* calls, same as std::atomic).
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_INTRIN_H
#define _WINCE_LIBCMIN_INTRIN_H

#include <stdlib.h> /* _byteswap_ushort/_ulong/_uint64 */

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__has_builtin) && __has_builtin(_rotl)
unsigned int _rotl(unsigned int value, int shift);
unsigned int _rotr(unsigned int value, int shift);
unsigned long _lrotl(unsigned long value, int shift);
unsigned long _lrotr(unsigned long value, int shift);
long _InterlockedIncrement(volatile long *target);
long _InterlockedDecrement(volatile long *target);
long _InterlockedExchange(volatile long *target, long value);
long _InterlockedCompareExchange(volatile long *target, long exchange,
                                 long comparand);
long _InterlockedExchangeAdd(volatile long *target, long value);
long _InterlockedAnd(volatile long *target, long value);
long _InterlockedOr(volatile long *target, long value);
long _InterlockedXor(volatile long *target, long value);
#else
static __inline unsigned int _rotl(unsigned int value, int shift) {
  return __builtin_rotateleft32(value, shift);
}
static __inline unsigned int _rotr(unsigned int value, int shift) {
  return __builtin_rotateright32(value, shift);
}
static __inline unsigned long _lrotl(unsigned long value, int shift) {
  return __builtin_rotateleft32((unsigned int)value, shift);
}
static __inline unsigned long _lrotr(unsigned long value, int shift) {
  return __builtin_rotateright32((unsigned int)value, shift);
}
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Watomic-alignment"
#endif
static __inline long _InterlockedIncrement(volatile long *target) {
  return __atomic_add_fetch((long *)target, 1, __ATOMIC_SEQ_CST);
}
static __inline long _InterlockedDecrement(volatile long *target) {
  return __atomic_sub_fetch((long *)target, 1, __ATOMIC_SEQ_CST);
}
static __inline long _InterlockedExchange(volatile long *target,
                                          long value) {
  return __atomic_exchange_n((long *)target, value, __ATOMIC_SEQ_CST);
}
static __inline long _InterlockedCompareExchange(volatile long *target,
                                                 long exchange,
                                                 long comparand) {
  long expected = comparand;
  __atomic_compare_exchange_n((long *)target, &expected, exchange, 0,
                              __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
  return expected;
}
static __inline long _InterlockedExchangeAdd(volatile long *target,
                                             long value) {
  return __atomic_fetch_add((long *)target, value, __ATOMIC_SEQ_CST);
}
static __inline long _InterlockedAnd(volatile long *target, long value) {
  return __atomic_fetch_and((long *)target, value, __ATOMIC_SEQ_CST);
}
static __inline long _InterlockedOr(volatile long *target, long value) {
  return __atomic_fetch_or((long *)target, value, __ATOMIC_SEQ_CST);
}
static __inline long _InterlockedXor(volatile long *target, long value) {
  return __atomic_fetch_xor((long *)target, value, __ATOMIC_SEQ_CST);
}
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#endif /* __has_builtin(_rotl) */

static __inline void _ReadWriteBarrier(void) {
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
}
static __inline void _ReadBarrier(void) {
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
}
static __inline void _WriteBarrier(void) {
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
}

#ifdef __cplusplus
}
#endif

/* __debugbreak/__nop are MSVC intrinsics, not functions. */
#define __debugbreak() __builtin_trap()
/* ARMv5TE has no NOP hint encoding; mov r0,r0 is the classic nop. */
#define __nop() __asm__ volatile("mov r0, r0")

#endif
