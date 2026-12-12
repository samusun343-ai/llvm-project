/*===-- math.c - WinCE minimal libc math completion (Phase 3a) ---*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * coredll forwards the classic double functions to FPCRT (acos, sin,
 * exp, log, pow, sqrt, fmod, frexp, ldexp, modf, ...; see
 * coredll.def).  ceil/floor/fabs are implemented locally below by
 * exact IEEE-754 bit operations instead of using the coredll
 * forwarders: they need no library help, and this keeps
 * std::unordered_map rehash (which reaches ceilf through
 * __math::ceil(float) on its first insertion, before any explicit
 * math use) off the not-yet-verified FPCRT calling convention.
 * This file implements the rest of the C99
 * surface generally on top of those primitives and IEEE-754 bit
 * operations: classification helpers are header macros, float
 * variants wrap the double ones (correctly rounded in most cases,
 * within 1 ulp), long double is 64-bit IEEE on this target so the
 * *l variants are the double implementations.  fma uses a
 * Dekker two-product/two-sum expansion so the result is the
 * correctly rounded one except for subnormal/overflow edges.
 *
 *===----------------------------------------------------------------------===*/
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

static uint64_t dbits(double x) {
  uint64_t u;
  memcpy(&u, &x, sizeof u);
  return u;
}
static double dfrom(uint64_t u) {
  double x;
  memcpy(&x, &u, sizeof x);
  return x;
}

double fabs(double x) { return dfrom(dbits(x) & ~(1ULL << 63)); }

/* ceil/floor by masking off the fractional mantissa bits.  Exact for
 * every finite input; NaN and infinities pass through unchanged,
 * signed zero is preserved (ceil(-0.5) is -0, floor(0.5) is +0). */
static double ceil_floor(double x, int is_ceil) {
  uint64_t u = dbits(x);
  int sign = (int)(u >> 63);
  int exp_field = (int)((u >> 52) & 0x7ff);
  if (exp_field == 0x7ff)
    return x; /* NaN or infinity */
  int exp = exp_field - 1023;
  if (exp >= 52)
    return x; /* already integral */
  if (exp < 0) {
    if (x == 0)
      return x;
    /* |x| < 1: result is 0 (with x's sign) or +-1. */
    if (is_ceil != sign)
      return sign ? -1.0 : 1.0;
    return dfrom((uint64_t)sign << 63);
  }
  uint64_t frac_mask = (1ULL << (52 - exp)) - 1;
  if ((u & frac_mask) == 0)
    return x; /* already integral */
  uint64_t truncated = u & ~frac_mask;
  if (is_ceil != sign)
    truncated += 1ULL << (52 - exp); /* round magnitude up */
  return dfrom(truncated);
}
double ceil(double x) { return ceil_floor(x, 1); }
double floor(double x) { return ceil_floor(x, 0); }

double copysign(double x, double y) {
  return dfrom((dbits(x) & ~(1ULL << 63)) | (dbits(y) & (1ULL << 63)));
}
double fmax(double x, double y) {
  if (isnan(x))
    return y;
  if (isnan(y))
    return x;
  return x > y ? x : y;
}
double fmin(double x, double y) {
  if (isnan(x))
    return y;
  if (isnan(y))
    return x;
  return x < y ? x : y;
}
double fdim(double x, double y) {
  double d = x - y;
  return d > 0 ? d : 0;
}
double trunc(double x) { return x < 0 ? ceil(x) : floor(x); }
double round(double x) {
  return x < 0 ? ceil(x - 0.5) : floor(x + 0.5);
}
double rint(double x) {
  /* Round to nearest, ties to even, via the 2^52 magic-number trick
   * (exact for |x| < 2^52; larger values are already integral). */
  if (!isfinite(x) || fabs(x) >= 4503599627370496.0)
    return x;
  double magic = copysign(4503599627370496.0, x);
  return (x + magic) - magic;
}
double nearbyint(double x) { return rint(x); }
long lrint(double x) { return (long)rint(x); }
long long llrint(double x) { return (long long)rint(x); }
long lround(double x) { return (long)round(x); }
long long llround(double x) { return (long long)round(x); }

double scalbn(double x, int n) { return ldexp(x, n); }
double scalbln(double x, long n) {
  if (n > 100000)
    n = 100000;
  if (n < -100000)
    n = -100000;
  return ldexp(x, (int)n);
}
int ilogb(double x) {
  if (x == 0)
    return FP_ILOGB0;
  if (isnan(x))
    return FP_ILOGBNAN;
  if (isinf(x))
    return 2147483647;
  int e;
  frexp(x, &e);
  return e - 1;
}
double logb(double x) {
  if (x == 0) {
    errno = ERANGE;
    return -INFINITY;
  }
  if (!isfinite(x))
    return fabs(x);
  return (double)ilogb(x);
}

double nextafter(double x, double y) {
  if (isnan(x) || isnan(y))
    return x + y;
  if (x == y)
    return y;
  uint64_t u = dbits(x);
  if (x == 0) {
    u = 1; /* smallest subnormal, sign applied below */
    return copysign(dfrom(u), y);
  }
  /* For positive x, magnitude grows with the bit pattern; for
   * negative x it shrinks.  Step toward y accordingly. */
  if ((y > x) == (x > 0))
    u++;
  else
    u--;
  return dfrom(u);
}
double nexttoward(double x, long double y) {
  return nextafter(x, (double)y);
}

double nan(const char *tagp) {
  (void)tagp;
  return dfrom(0x7ff8000000000000ULL);
}

double hypot(double x, double y) {
  x = fabs(x);
  y = fabs(y);
  if (isinf(x) || isinf(y))
    return INFINITY;
  if (x < y) {
    double t = x;
    x = y;
    y = t;
  }
  if (x == 0)
    return 0;
  double r = y / x;
  return x * sqrt(1 + r * r);
}

double remainder(double x, double y) {
  if (y == 0 || isinf(x)) {
    errno = EDOM;
    return NAN;
  }
  double q = rint(x / y);
  return x - q * y;
}
double remquo(double x, double y, int *quo) {
  if (y == 0 || isinf(x)) {
    errno = EDOM;
    if (quo)
      *quo = 0;
    return NAN;
  }
  double q = rint(x / y);
  if (quo) {
    /* Low 3 bits of the quotient with its sign, per C99. */
    long long qi = (long long)fmod(q, 8.0);
    *quo = (int)qi;
  }
  return x - q * y;
}

double exp2(double x) {
  if (x > 1024) {
    errno = ERANGE;
    return INFINITY;
  }
  if (x < -1075) {
    errno = ERANGE;
    return 0;
  }
  int n = (int)floor(x);
  double frac = x - n;
  /* 2^frac via exp(frac*ln2); frac in [0,1). */
  return ldexp(exp(frac * 0.69314718055994530942), n);
}
double expm1(double x) {
  if (fabs(x) < 0.5) {
    /* Taylor series; converges quickly in this range. */
    double sum = x, term = x;
    for (int i = 2; i < 30; i++) {
      term *= x / i;
      sum += term;
      if (fabs(term) < fabs(sum) * 1e-18)
        break;
    }
    return sum;
  }
  return exp(x) - 1;
}
double log2(double x) { return log(x) / 0.69314718055994530942; }
double log1p(double x) {
  if (fabs(x) < 0.5) {
    /* log1p(x) = 2*atanh(x/(2+x)); series in u=x/(2+x), |u|<0.2. */
    double u = x / (2 + x);
    double u2 = u * u, sum = u, term = u;
    for (int i = 3; i < 60; i += 2) {
      term *= u2;
      sum += term / i;
      if (fabs(term) < 1e-19)
        break;
    }
    return 2 * sum;
  }
  return log(1 + x);
}

double asinh(double x) {
  double ax = fabs(x);
  double r = ax > 1e150 ? log(ax) + 0.69314718055994530942
                        : log(ax + sqrt(ax * ax + 1));
  return copysign(r, x);
}
double acosh(double x) {
  if (x < 1) {
    errno = EDOM;
    return NAN;
  }
  if (x > 1e150)
    return log(x) + 0.69314718055994530942;
  return log(x + sqrt(x - 1) * sqrt(x + 1));
}
double atanh(double x) {
  if (fabs(x) > 1) {
    errno = EDOM;
    return NAN;
  }
  if (fabs(x) == 1) {
    errno = ERANGE;
    return copysign(INFINITY, x);
  }
  return 0.5 * log1p(2 * x / (1 - x));
}

double cbrt(double x) {
  if (x == 0 || !isfinite(x))
    return x;
  double y = pow(fabs(x), 1.0 / 3.0);
  /* Two Newton steps remove pow()'s error. */
  for (int i = 0; i < 2; i++)
    y = (2 * y + fabs(x) / (y * y)) / 3;
  return copysign(y, x);
}

double erf(double x) {
  if (isnan(x))
    return x;
  double ax = fabs(x);
  double r;
  if (ax < 2.5) {
    /* Maclaurin series erf(x) = 2/sqrt(pi) * sum (-1)^n x^(2n+1)/(n!(2n+1)) */
    double sum = ax, term = ax, x2 = ax * ax;
    for (int n = 1; n < 60; n++) {
      term *= -x2 / n;
      double add = term / (2 * n + 1);
      sum += add;
      if (fabs(add) < 1e-18)
        break;
    }
    r = sum * 1.12837916709551257390; /* 2/sqrt(pi) */
  } else {
    r = 1 - erfc(ax);
  }
  return copysign(r, x);
}
double erfc(double x) {
  if (isnan(x))
    return x;
  if (x < 0)
    return 2 - erfc(-x);
  if (x < 2.5)
    return 1 - erf(x);
  /* Continued fraction for the complementary error function
   * (Lentz-style evaluation of the standard CF). */
  double tiny = 1e-300;
  double b = x + 0.5, c = 1 / tiny, d = 1 / b, h = d;
  for (int i = 1; i < 100; i++) {
    double an = -i * (i - 0.5);
    b += 2;
    d = 1 / (an * d + b);
    c = b + an / c;
    double delta = c * d;
    h *= delta;
    if (fabs(delta - 1) < 1e-16)
      break;
  }
  return exp(-x * x) * x * h * 0.56418958354775628695; /* 1/sqrt(pi) */
}

double lgamma(double x) {
  if (x == trunc(x) && x <= 0) {
    errno = EDOM;
    return INFINITY;
  }
  if (x < 0.5) {
    /* Reflection: Gamma(x)Gamma(1-x) = pi/sin(pi x). */
    double s = sin(3.14159265358979323846 * x);
    return log(3.14159265358979323846 / fabs(s)) - lgamma(1 - x);
  }
  /* Shift up to x >= 12, then Stirling series with Bernoulli terms. */
  double shift = 0;
  while (x < 12) {
    shift -= log(x);
    x += 1;
  }
  double inv = 1 / x, inv2 = inv * inv;
  double series = inv * (1.0 / 12 - inv2 * (1.0 / 360 - inv2 * (1.0 / 1260 -
                        inv2 * (1.0 / 1680 - inv2 / 1188))));
  return (x - 0.5) * log(x) - x + 0.91893853320467274178 /* log(sqrt(2pi)) */
         + series + shift;
}
double tgamma(double x) {
  if (x == trunc(x) && x <= 0) {
    errno = EDOM;
    return NAN;
  }
  if (x < 0) {
    /* Reflection, keeping the sign. */
    double s = sin(3.14159265358979323846 * x);
    return 3.14159265358979323846 / (s * tgamma(1 - x));
  }
  double r = exp(lgamma(x));
  if (isinf(r))
    errno = ERANGE;
  return r;
}

double fma(double x, double y, double z) {
  if (isnan(x) || isnan(y) || isnan(z))
    return x + y + z;
  if (isinf(x) || isinf(y)) {
    if (x == 0 || y == 0 || (isinf(z) && signbit(x * y) != signbit(z))) {
      errno = EDOM;
      return NAN;
    }
    return x * y + z;
  }
  /* Dekker split two-product + two-sum: p+e == x*y exactly,
   * then add z with error tracking. */
  const double splitter = 134217729.0; /* 2^27+1 */
  double xs = x * splitter, xh = xs - (xs - x), xl = x - xh;
  double ys = y * splitter, yh = ys - (ys - y), yl = y - yh;
  double p = x * y;
  double e = ((xh * yh - p) + xh * yl + xl * yh) + xl * yl;
  double s = p + z;
  double bb = s - p;
  double err = (p - (s - bb)) + (z - bb);
  return s + (e + err);
}

/* --- float variants: wrap double --- */
#define FWRAP(name)                                                            \
  float name##f(float x) { return (float)name(x); }
#define FWRAP2(name)                                                           \
  float name##f(float x, float y) { return (float)name(x, y); }
FWRAP(acos) FWRAP(asin) FWRAP(atan) FWRAP2(atan2) FWRAP(ceil) FWRAP(cos)
FWRAP(cosh) FWRAP(exp) FWRAP(fabs) FWRAP(floor) FWRAP2(fmod) FWRAP(log)
FWRAP(log10) FWRAP2(pow) FWRAP(sin) FWRAP(sinh) FWRAP(sqrt) FWRAP(tan)
FWRAP(tanh) FWRAP(acosh) FWRAP(asinh) FWRAP(atanh) FWRAP(cbrt)
FWRAP2(copysign) FWRAP(erf) FWRAP(erfc) FWRAP(exp2) FWRAP(expm1)
FWRAP2(fdim) FWRAP2(fmax) FWRAP2(fmin) FWRAP2(hypot) FWRAP(lgamma)
FWRAP(log1p) FWRAP(log2) FWRAP(logb) FWRAP(nearbyint) FWRAP2(nextafter)
FWRAP2(remainder) FWRAP(rint) FWRAP(round) FWRAP(tgamma) FWRAP(trunc)
#undef FWRAP
#undef FWRAP2

float frexpf(float x, int *e) { return (float)frexp(x, e); }
float ldexpf(float x, int n) { return (float)ldexp(x, n); }
float modff(float x, float *iptr) {
  double di;
  double r = modf(x, &di);
  *iptr = (float)di;
  return (float)r;
}
float fmaf(float x, float y, float z) { return (float)fma(x, y, z); }
int ilogbf(float x) { return ilogb(x); }
long lrintf(float x) { return lrint(x); }
long long llrintf(float x) { return llrint(x); }
long lroundf(float x) { return lround(x); }
long long llroundf(float x) { return llround(x); }
float nanf(const char *tagp) { return (float)nan(tagp); }
float nexttowardf(float x, long double y) {
  return (float)nextafter(x, (double)y);
}
float remquof(float x, float y, int *quo) {
  return (float)remquo(x, y, quo);
}
float scalbnf(float x, int n) { return (float)scalbn(x, n); }
float scalblnf(float x, long n) { return (float)scalbln(x, n); }

/* --- long double variants: long double == double here --- */
#define LWRAP(name)                                                            \
  long double name##l(long double x) { return name(x); }
#define LWRAP2(name)                                                           \
  long double name##l(long double x, long double y) { return name(x, y); }
LWRAP(acos) LWRAP(asin) LWRAP(atan) LWRAP2(atan2) LWRAP(ceil) LWRAP(cos)
LWRAP(cosh) LWRAP(exp) LWRAP(fabs) LWRAP(floor) LWRAP2(fmod) LWRAP(log)
LWRAP(log10) LWRAP2(pow) LWRAP(sin) LWRAP(sinh) LWRAP(sqrt) LWRAP(tan)
LWRAP(tanh) LWRAP(acosh) LWRAP(asinh) LWRAP(atanh) LWRAP(cbrt)
LWRAP2(copysign) LWRAP(erf) LWRAP(erfc) LWRAP(exp2) LWRAP(expm1)
LWRAP2(fdim) LWRAP2(fmax) LWRAP2(fmin) LWRAP2(hypot) LWRAP(lgamma)
LWRAP(log1p) LWRAP(log2) LWRAP(logb) LWRAP(nearbyint) LWRAP2(nextafter)
LWRAP2(remainder) LWRAP(rint) LWRAP(round) LWRAP(tgamma) LWRAP(trunc)
#undef LWRAP
#undef LWRAP2

long double frexpl(long double x, int *e) { return frexp(x, e); }
long double ldexpl(long double x, int n) { return ldexp(x, n); }
long double modfl(long double x, long double *iptr) {
  double di;
  double r = modf(x, &di);
  *iptr = di;
  return r;
}
long double fmal(long double x, long double y, long double z) {
  return fma(x, y, z);
}
int ilogbl(long double x) { return ilogb(x); }
long lrintl(long double x) { return lrint(x); }
long long llrintl(long double x) { return llrint(x); }
long lroundl(long double x) { return lround(x); }
long long llroundl(long double x) { return llround(x); }
long double nanl(const char *tagp) { return nan(tagp); }
long double nexttowardl(long double x, long double y) {
  return nextafter(x, y);
}
long double remquol(long double x, long double y, int *quo) {
  return remquo(x, y, quo);
}
long double scalbnl(long double x, int n) { return scalbn(x, n); }
long double scalblnl(long double x, long n) { return scalbln(x, n); }

/* --- MSVC CRT names (design/msvc.md) --- */

int _finite(double x) { return isfinite(x) ? 1 : 0; }
int _isnan(double x) { return isnan(x) ? 1 : 0; }

/* _fpclass return values are the _FPCLASS_* constants in math.h
 * (same numbering MSVC uses). */
int _fpclass(double x) {
  uint64_t u = dbits(x);
  int sign = (u >> 63) != 0;
  uint64_t exp = (u >> 52) & 0x7ff;
  uint64_t frac = u & ((1ULL << 52) - 1);
  if (exp == 0x7ff) {
    if (frac == 0)
      return sign ? _FPCLASS_NINF : _FPCLASS_PINF;
    return (frac >> 51) ? _FPCLASS_QNAN : _FPCLASS_SNAN;
  }
  if (exp == 0) {
    if (frac == 0)
      return sign ? _FPCLASS_NZ : _FPCLASS_PZ;
    return sign ? _FPCLASS_ND : _FPCLASS_PD;
  }
  return sign ? _FPCLASS_NN : _FPCLASS_PN;
}

double _hypot(double x, double y) { return hypot(x, y); }
double _copysign(double x, double y) { return copysign(x, y); }
double _chgsign(double x) { return -x; }
double _scalb(double x, long n) { return scalbn(x, (int)n); }
double _logb(double x) { return logb(x); }
double _nextafter(double x, double y) { return nextafter(x, y); }
