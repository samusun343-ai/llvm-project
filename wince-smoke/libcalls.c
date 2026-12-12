// Phase 1a smoke test: code that needs AEABI libcalls.
//
// Compiled for armv5te-unknown-wince (soft-float), these operations must
// lower to __aeabi_* calls (__aeabi_idiv, __aeabi_ldivmod, __aeabi_ddiv,
// __aeabi_fadd, __aeabi_memcpy, ...), not to the generic (__divdi3) or
// desktop-Windows (__rt_sdiv) names. The CI workflow checks the
// undefined symbols of this object and links it against the freshly
// built compiler-rt builtins archive.
//
// The 64-bit atomic and the __thread variable additionally pull in the
// lock-based __atomic_* implementation (atomic.c; ARMv5TE has no
// LDREX/STREX) and __emutls_get_address (emutls.c).

struct big {
  char data[64];
};

__thread int tls_counter;

long long atomic_counter;

int libcall_smoke(int a, int b, long long c, long long d, double e, double f,
                  float g, float h, struct big *dst, const struct big *src) {
  int q = a / b;           // __aeabi_idiv
  int r = a % b;           // __aeabi_idivmod
  long long lq = c / d;    // __aeabi_ldivmod
  unsigned long long uq =
      (unsigned long long)c / (unsigned long long)d; // __aeabi_uldivmod
  double dd = e / f;                                 // __aeabi_ddiv
  double da = e + f;                                 // __aeabi_dadd
  float fa = g + h;                                  // __aeabi_fadd
  float fd = g / h;                                  // __aeabi_fdiv
  int di = (int)dd;                                  // __aeabi_d2iz
  double id = (double)a;                             // __aeabi_i2d
  *dst = *src;                                       // __aeabi_memcpy
  tls_counter += q;                                  // __emutls_get_address
  long long prev =
      __atomic_fetch_add(&atomic_counter, lq, __ATOMIC_SEQ_CST); // __atomic_fetch_add_8
  return q + r + (int)lq + (int)uq + di + (int)da + (int)fa + (int)fd +
         (int)id + tls_counter + (int)prev + dst->data[0];
}
