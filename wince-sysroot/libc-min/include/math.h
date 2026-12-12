/*===-- math.h - WinCE minimal libc (Phase 3a) --------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Superset of the bootstrap wince-sysroot/include/math.h.  The double
 * transcendental/algebraic functions are provided by the device:
 * coredll forwards them to FPCRT (ordinals confirmed against the
 * device-generated def, read-only; see wince-sysroot/coredll.def).
 * float/long double variants and the C99 classification/rounding
 * family that coredll does not export are implemented generally in
 * src/math.c (long double is 64-bit IEEE on this target, same as
 * double).  Calling-convention agreement with FPCRT (soft-float
 * AAPCS argument passing) still needs QEMU confirmation; cxx_run
 * exercises sqrt/sin for exactly that.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_MATH_H
#define _WINCE_LIBCMIN_MATH_H

#ifdef __cplusplus
extern "C" {
#endif

typedef float float_t;
typedef double double_t;

#define HUGE_VAL (__builtin_huge_val())
#define HUGE_VALF (__builtin_huge_valf())
#define INFINITY (__builtin_inff())
#define NAN (__builtin_nanf(""))

#define FP_NAN 0
#define FP_INFINITE 1
#define FP_ZERO 2
#define FP_SUBNORMAL 3
#define FP_NORMAL 4

#define FP_ILOGB0 (-2147483647 - 1)
#define FP_ILOGBNAN 2147483647

#define MATH_ERRNO 1
#define MATH_ERREXCEPT 2
#define math_errhandling MATH_ERRNO

#define fpclassify(x)                                                          \
  (__builtin_fpclassify(FP_NAN, FP_INFINITE, FP_NORMAL, FP_SUBNORMAL,          \
                        FP_ZERO, (x)))
#define isfinite(x) __builtin_isfinite(x)
#define isinf(x) __builtin_isinf_sign(x)
#define isnan(x) __builtin_isnan(x)
#define isnormal(x) __builtin_isnormal(x)
#define signbit(x) __builtin_signbit(x)
#define isgreater(x, y) __builtin_isgreater(x, y)
#define isgreaterequal(x, y) __builtin_isgreaterequal(x, y)
#define isless(x, y) __builtin_isless(x, y)
#define islessequal(x, y) __builtin_islessequal(x, y)
#define islessgreater(x, y) __builtin_islessgreater(x, y)
#define isunordered(x, y) __builtin_isunordered(x, y)

/* Provided by coredll -> FPCRT forwarders (see coredll.def). */
double acos(double x);
double asin(double x);
double atan(double x);
double atan2(double y, double x);
double ceil(double x);
double cos(double x);
double cosh(double x);
double exp(double x);
double fabs(double x);
double floor(double x);
double fmod(double x, double y);
double frexp(double x, int *exp);
double ldexp(double x, int exp);
double log(double x);
double log10(double x);
double modf(double x, double *iptr);
double pow(double x, double y);
double sin(double x);
double sinh(double x);
double sqrt(double x);
double tan(double x);
double tanh(double x);

/* Implemented in src/math.c (general forms; float wraps double). */
double acosh(double x);
double asinh(double x);
double atanh(double x);
double cbrt(double x);
double copysign(double x, double y);
double erf(double x);
double erfc(double x);
double exp2(double x);
double expm1(double x);
double fdim(double x, double y);
double fma(double x, double y, double z);
double fmax(double x, double y);
double fmin(double x, double y);
double hypot(double x, double y);
int ilogb(double x);
double lgamma(double x);
long long llrint(double x);
long long llround(double x);
double log1p(double x);
double log2(double x);
double logb(double x);
long lrint(double x);
long lround(double x);
double nan(const char *tagp);
double nearbyint(double x);
double nextafter(double x, double y);
double nexttoward(double x, long double y);
double remainder(double x, double y);
double remquo(double x, double y, int *quo);
double rint(double x);
double round(double x);
double scalbln(double x, long n);
double scalbn(double x, int n);
double tgamma(double x);
double trunc(double x);

float acosf(float x);
float asinf(float x);
float atanf(float x);
float atan2f(float y, float x);
float ceilf(float x);
float cosf(float x);
float coshf(float x);
float expf(float x);
float fabsf(float x);
float floorf(float x);
float fmodf(float x, float y);
float frexpf(float x, int *exp);
float ldexpf(float x, int exp);
float logf(float x);
float log10f(float x);
float modff(float x, float *iptr);
float powf(float x, float y);
float sinf(float x);
float sinhf(float x);
float sqrtf(float x);
float tanf(float x);
float tanhf(float x);
float acoshf(float x);
float asinhf(float x);
float atanhf(float x);
float cbrtf(float x);
float copysignf(float x, float y);
float erff(float x);
float erfcf(float x);
float exp2f(float x);
float expm1f(float x);
float fdimf(float x, float y);
float fmaf(float x, float y, float z);
float fmaxf(float x, float y);
float fminf(float x, float y);
float hypotf(float x, float y);
int ilogbf(float x);
float lgammaf(float x);
long long llrintf(float x);
long long llroundf(float x);
float log1pf(float x);
float log2f(float x);
float logbf(float x);
long lrintf(float x);
long lroundf(float x);
float nanf(const char *tagp);
float nearbyintf(float x);
float nextafterf(float x, float y);
float nexttowardf(float x, long double y);
float remainderf(float x, float y);
float remquof(float x, float y, int *quo);
float rintf(float x);
float roundf(float x);
float scalblnf(float x, long n);
float scalbnf(float x, int n);
float tgammaf(float x);
float truncf(float x);

/* long double == double on armv5te soft-float. */
long double acosl(long double x);
long double asinl(long double x);
long double atanl(long double x);
long double atan2l(long double y, long double x);
long double ceill(long double x);
long double cosl(long double x);
long double coshl(long double x);
long double expl(long double x);
long double fabsl(long double x);
long double floorl(long double x);
long double fmodl(long double x, long double y);
long double frexpl(long double x, int *exp);
long double ldexpl(long double x, int exp);
long double logl(long double x);
long double log10l(long double x);
long double modfl(long double x, long double *iptr);
long double powl(long double x, long double y);
long double sinl(long double x);
long double sinhl(long double x);
long double sqrtl(long double x);
long double tanl(long double x);
long double tanhl(long double x);
long double acoshl(long double x);
long double asinhl(long double x);
long double atanhl(long double x);
long double cbrtl(long double x);
long double copysignl(long double x, long double y);
long double erfl(long double x);
long double erfcl(long double x);
long double exp2l(long double x);
long double expm1l(long double x);
long double fdiml(long double x, long double y);
long double fmal(long double x, long double y, long double z);
long double fmaxl(long double x, long double y);
long double fminl(long double x, long double y);
long double hypotl(long double x, long double y);
int ilogbl(long double x);
long double lgammal(long double x);
long long llrintl(long double x);
long long llroundl(long double x);
long double log1pl(long double x);
long double log2l(long double x);
long double logbl(long double x);
long lrintl(long double x);
long lroundl(long double x);
long double nanl(const char *tagp);
long double nearbyintl(long double x);
long double nextafterl(long double x, long double y);
long double nexttowardl(long double x, long double y);
long double remainderl(long double x, long double y);
long double remquol(long double x, long double y, int *quo);
long double rintl(long double x);
long double roundl(long double x);
long double scalblnl(long double x, long n);
long double scalbnl(long double x, int n);
long double tgammal(long double x);
long double truncl(long double x);

/* MSVC CRT names (design/msvc.md). */
#define _FPCLASS_SNAN 0x0001
#define _FPCLASS_QNAN 0x0002
#define _FPCLASS_NINF 0x0004
#define _FPCLASS_NN 0x0008
#define _FPCLASS_ND 0x0010
#define _FPCLASS_NZ 0x0020
#define _FPCLASS_PZ 0x0040
#define _FPCLASS_PD 0x0080
#define _FPCLASS_PN 0x0100
#define _FPCLASS_PINF 0x0200
int _finite(double x);
int _isnan(double x);
int _fpclass(double x);
double _hypot(double x, double y);
double _copysign(double x, double y);
double _chgsign(double x);
double _scalb(double x, long n);
double _logb(double x);
double _nextafter(double x, double y);

#ifdef __cplusplus
}
#endif
#endif
