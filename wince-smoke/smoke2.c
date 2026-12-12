// Phase 0/1a smoke v2: direct evidence via a result file.
//
// Unlike smoke.c (which only returns a value the launcher cannot
// observe), this program writes \Storage Card\RESULT-SMOKE.TXT with
// the outcome of every check, so a QEMU run is judged by reading the
// file back from the SD image. See qemu/smoke-v2.md in the sandbox
// for the run procedure and the pass/fail criteria.
//
// What it proves, in one run:
//   * the PE loads and the entry point executes in ARM mode
//     (the toolchain default; Thumb is opt-in),
//   * coredll ordinal imports resolve and work: CreateFileW,
//     WriteFile, FlushFileBuffers, CloseHandle, GetTickCount,
//     Sleep, GetLastError,
//   * Sleep actually delays (GetTickCount advances across it),
//   * AEABI libcalls from compiler-rt builtins compute correctly
//     (signed/unsigned 32- and 64-bit division, 64-bit multiply,
//     double/float arithmetic and conversions, struct copy via
//     __aeabi_memcpy).
//
// No CRT: entry is WinMainCRTStartup, formatting is done by hand.
// Link with the builtins archive (and stubs.c until a real libc
// exists), e.g.:
//   clang -target armv5te-unknown-wince -marm -mfloat-abi=soft \
//     -nostdlib -nostartfiles -fuse-ld=lld -o smoke2.exe \
//     smoke2.c stubs.o <builtins>.a coredll2.lib \
//     -Wl,--entry,WinMainCRTStartup -Wl,--subsystem,windowsce:6.0
//
// Ordinals are the target device's coredll exports, confirmed
// against the device-derived generated def (read-only reference;
// only the numbers are reproduced here, in coredll2.def):
//   CreateFileW @168, WriteFile @171, FlushFileBuffers @175,
//   Sleep @496, GetLastError @516, GetTickCount @535,
//   CloseHandle @553.
// Note: GetTickCount is @535, not @1 (smoke.c/coredll.def/CI were
// corrected to match).
//
// All API calls use valid arguments only.

typedef unsigned long DWORD;
typedef int BOOL;
typedef void *HANDLE;

__declspec(dllimport) HANDLE CreateFileW(const unsigned short *name,
                                         DWORD access, DWORD share,
                                         void *security, DWORD disposition,
                                         DWORD flags, HANDLE template_file);
__declspec(dllimport) BOOL WriteFile(HANDLE file, const void *buffer,
                                     DWORD bytes, DWORD *written,
                                     void *overlapped);
__declspec(dllimport) BOOL FlushFileBuffers(HANDLE file);
__declspec(dllimport) BOOL CloseHandle(HANDLE object);
__declspec(dllimport) DWORD GetTickCount(void);
__declspec(dllimport) void Sleep(DWORD milliseconds);
__declspec(dllimport) DWORD GetLastError(void);

#define GENERIC_WRITE 0x40000000UL
#define CREATE_ALWAYS 2UL
#define FILE_ATTRIBUTE_NORMAL 0x80UL
#define INVALID_HANDLE_VALUE ((HANDLE)-1)

// \Storage Card\RESULT-SMOKE.TXT as explicit UTF-16, so the path is
// correct regardless of the wchar_t width the compiler was given.
static const unsigned short result_path[] = {
    '\\', 'S', 't', 'o', 'r', 'a', 'g', 'e', ' ', 'C', 'a', 'r', 'd', '\\',
    'R', 'E', 'S', 'U', 'L', 'T', '-', 'S', 'M', 'O', 'K', 'E', '.', 'T',
    'X', 'T', 0};

// Volatile inputs: the compiler must emit real libcalls instead of
// constant-folding the arithmetic under test.
static volatile int in_i1 = -1000000;
static volatile int in_i2 = 7;
static volatile unsigned in_u1 = 4000000000u;
static volatile unsigned in_u2 = 7u;
static volatile long long in_l1 = -5000000000LL;
static volatile long long in_l2 = 7LL;
static volatile unsigned long long in_ul1 = 10000000000ULL;
static volatile unsigned long long in_ul2 = 3ULL;
static volatile long long in_m1 = 123456789LL;
static volatile long long in_m2 = 987654321LL;
static volatile double in_d1 = 355.0;
static volatile double in_d2 = 113.0;
static volatile double in_d3 = 1.5;
static volatile double in_d4 = 2.25;
static volatile float in_f1 = 22.0f;
static volatile float in_f2 = 7.0f;

struct block {
  unsigned char data[64];
};

// --- tiny output builder (no printf, no CRT) ----------------------

static char out[1024];
static unsigned out_len;

static void put_ch(char c) {
  if (out_len < sizeof(out))
    out[out_len++] = c;
}

static void put_str(const char *s) {
  while (*s)
    put_ch(*s++);
}

static void put_u32(DWORD v) {
  char digits[10];
  unsigned n = 0;
  if (v == 0) {
    put_ch('0');
    return;
  }
  while (v != 0) {
    digits[n++] = (char)('0' + (v % 10u));
    v /= 10u;
  }
  while (n != 0)
    put_ch(digits[--n]);
}

static void put_i32(long v) {
  if (v < 0) {
    put_ch('-');
    put_u32((DWORD)(-v));
  } else {
    put_u32((DWORD)v);
  }
}

static void put_hex32(DWORD v) {
  static const char hex[] = "0123456789abcdef";
  put_str("0x");
  for (int shift = 28; shift >= 0; shift -= 4)
    put_ch(hex[(v >> shift) & 0xfu]);
}

static void put_kv_u(const char *key, DWORD v) {
  put_str(key);
  put_ch('=');
  put_u32(v);
  put_ch('\n');
}

static void put_kv_i(const char *key, long v) {
  put_str(key);
  put_ch('=');
  put_i32(v);
  put_ch('\n');
}

// Check bits, in the order they are reported. A set bit in
// fail_mask names the first thing to look at.
enum {
  CHK_TICK = 1u << 0,   // GetTickCount advanced across Sleep(200)
  CHK_IDIV = 1u << 1,   // __aeabi_idiv / idivmod
  CHK_UIDIV = 1u << 2,  // __aeabi_uidiv / uidivmod
  CHK_LDIV = 1u << 3,   // __aeabi_ldivmod
  CHK_ULDIV = 1u << 4,  // __aeabi_uldivmod
  CHK_LMUL = 1u << 5,   // 64-bit multiply
  CHK_DDIV = 1u << 6,   // __aeabi_ddiv (+ d2iz scaling)
  CHK_DARITH = 1u << 7, // __aeabi_dadd / dmul
  CHK_FDIV = 1u << 8,   // __aeabi_fdiv (+ f2iz scaling)
  CHK_MEMCPY = 1u << 9, // struct copy (__aeabi_memcpy)
  CHK_WRITE = 1u << 10, // WriteFile wrote every byte of the body
  CHK_FLUSH = 1u << 11  // FlushFileBuffers (body) returned TRUE
  // CloseHandle cannot report into the file it closes; a close
  // failure after a pass=1 trailer shows up only in the exit code,
  // which the launcher does not surface. It is called with a valid
  // handle and its result is not part of the file verdict.
};

int WinMainCRTStartup(void) {
  DWORD fail = 0;

  // --- Sleep / GetTickCount ---------------------------------------
  DWORD tick0 = GetTickCount();
  Sleep(200);
  DWORD tick1 = GetTickCount();
  DWORD tick_delta = tick1 - tick0; // unsigned: wrap-safe
  // Sleep(200) must advance the tick by roughly 200 ms. The window
  // is wide (timer granularity, emulator speed) but excludes both
  // "Sleep returned instantly" and "tick is not milliseconds".
  if (tick_delta < 100 || tick_delta > 5000)
    fail |= CHK_TICK;

  // --- AEABI libcalls ----------------------------------------------
  int iq = in_i1 / in_i2;  // -142857
  int ir = in_i1 % in_i2;  // -1
  if (iq != -142857 || ir != -1)
    fail |= CHK_IDIV;

  unsigned uq = in_u1 / in_u2; // 571428571
  unsigned ur = in_u1 % in_u2; // 3
  if (uq != 571428571u || ur != 3u)
    fail |= CHK_UIDIV;

  long long lq = in_l1 / in_l2; // -714285714
  long long lr = in_l1 % in_l2; // -2
  if (lq != -714285714LL || lr != -2LL)
    fail |= CHK_LDIV;

  unsigned long long ulq = in_ul1 / in_ul2; // 3333333333
  unsigned long long ulr = in_ul1 % in_ul2; // 1
  if (ulq != 3333333333ULL || ulr != 1ULL)
    fail |= CHK_ULDIV;

  long long lm = in_m1 * in_m2; // 121932631112635269
  if (lm != 121932631112635269LL)
    fail |= CHK_LMUL;

  double dd = in_d1 / in_d2;            // 355/113 = 3.14159292...
  long dd_scaled = (long)(dd * 1000000.0); // 3141592
  if (dd_scaled != 3141592L)
    fail |= CHK_DDIV;

  double da = (in_d3 + in_d4) * 4.0; // (1.5 + 2.25) * 4 = 15
  if ((long)da != 15L)
    fail |= CHK_DARITH;

  float fd = in_f1 / in_f2;              // 22/7 = 3.142857...
  long fd_scaled = (long)(fd * 100000.0f); // 314285
  if (fd_scaled != 314285L)
    fail |= CHK_FDIV;

  struct block src, dst;
  for (unsigned i = 0; i < sizeof(src.data); i++)
    src.data[i] = (unsigned char)(i * 3u + 1u);
  dst = src; // __aeabi_memcpy
  unsigned sum = 0;
  for (unsigned i = 0; i < sizeof(dst.data); i++)
    sum += dst.data[i];
  // sum_{i=0..63} (3i+1) = 3*2016 + 64 = 6112
  if (sum != 6112u)
    fail |= CHK_MEMCPY;

  // --- result file ---------------------------------------------------
  // Body first, then a trailer line with the final verdict (the
  // write/flush outcome is only known after the body is written).
  // A truncated file (no trailer) is thus distinguishable from a
  // complete one.
  put_str("SMOKE2 BEGIN\n");
  put_kv_u("tick0", tick0);
  put_kv_u("tick1", tick1);
  put_kv_u("tick_delta", tick_delta);
  put_kv_i("idiv_q", iq);
  put_kv_i("idiv_r", ir);
  put_kv_u("uidiv_q", uq);
  put_kv_u("uidiv_r", ur);
  put_kv_i("ldiv_q_lo", (long)(unsigned)lq);
  put_kv_i("ldiv_r", (long)lr);
  put_kv_u("uldiv_q_lo", (DWORD)ulq);
  put_kv_u("uldiv_q_hi", (DWORD)(ulq >> 32));
  put_kv_u("uldiv_r", (DWORD)ulr);
  put_kv_u("lmul_lo", (DWORD)(unsigned long long)lm);
  put_kv_u("lmul_hi", (DWORD)((unsigned long long)lm >> 32));
  put_kv_i("ddiv_scaled", dd_scaled);
  put_kv_i("darith", (long)da);
  put_kv_i("fdiv_scaled", fd_scaled);
  put_kv_u("memcpy_sum", sum);
  put_str("fail_mask_body=");
  put_hex32(fail);
  put_ch('\n');

  HANDLE file = CreateFileW(result_path, GENERIC_WRITE, 0, 0,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
  if (file == INVALID_HANDLE_VALUE)
    return 2; // cannot report; judged as FAIL (no result file)

  DWORD written = 0;
  BOOL ok_write = WriteFile(file, out, out_len, &written, 0);
  if (!ok_write || written != out_len)
    fail |= CHK_WRITE;

  // Trailer: final verdict. pass=1 requires every body check plus
  // the write itself; flush/close are reported in the same line
  // but, happening after this write, their bits describe the
  // flush of the body and are folded in before the trailer write.
  BOOL ok_flush = FlushFileBuffers(file);
  if (!ok_flush)
    fail |= CHK_FLUSH;

  out_len = 0;
  put_str("SMOKE2 DONE pass=");
  put_ch(fail == 0 ? '1' : '0');
  put_str(" fail_mask=");
  put_hex32(fail);
  put_str(" last_error=");
  put_u32(GetLastError());
  put_ch('\n');

  DWORD written2 = 0;
  BOOL ok_write2 = WriteFile(file, out, out_len, &written2, 0);
  BOOL ok_flush2 = FlushFileBuffers(file);
  BOOL ok_close = CloseHandle(file);

  if (fail != 0)
    return 1;
  if (!ok_write2 || written2 != out_len || !ok_flush2 || !ok_close)
    return 3; // body passed but the trailer did not land cleanly
  return 0;
}
