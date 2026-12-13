// Phase 1a smoke-test stubs.
//
// The builtins archive references a small set of libc and WinCE API
// functions (malloc/free for emutls, critical sections and TLS slots
// for emutls/atomic, memcpy for __aeabi_memcpy). The real providers are
// the future libc (Phase 1b/1c) and coredll import libraries, neither
// of which exists in this smoke test yet. These stubs exist only so
// the link can be verified; they are single-threaded and must never be
// shipped. Compile with -fno-builtin so the byte loops below are not
// turned back into memcpy/memset calls.

#include <stddef.h>

// --- libc ------------------------------------------------------------

static char arena[64 * 1024];
static size_t arena_used;

void *malloc(size_t size) {
  size = (size + 7) & ~(size_t)7;
  if (arena_used + size > sizeof(arena))
    return NULL;
  void *p = arena + arena_used;
  arena_used += size;
  return p;
}

void free(void *ptr) { (void)ptr; }

void *realloc(void *ptr, size_t size) {
  void *p = malloc(size);
  if (p && ptr) {
    const unsigned char *s = (const unsigned char *)ptr;
    unsigned char *d = (unsigned char *)p;
    for (size_t i = 0; i < size; i++)
      d[i] = s[i];
  }
  return p;
}

void abort(void) {
  for (;;) {
  }
}

int atexit(void (*func)(void)) {
  (void)func;
  return 0;
}

void *memcpy(void *dest, const void *src, size_t n) {
  unsigned char *d = (unsigned char *)dest;
  const unsigned char *s = (const unsigned char *)src;
  for (size_t i = 0; i < n; i++)
    d[i] = s[i];
  return dest;
}

void *memmove(void *dest, const void *src, size_t n) {
  unsigned char *d = (unsigned char *)dest;
  const unsigned char *s = (const unsigned char *)src;
  if (d < s) {
    for (size_t i = 0; i < n; i++)
      d[i] = s[i];
  } else {
    for (size_t i = n; i > 0; i--)
      d[i - 1] = s[i - 1];
  }
  return dest;
}

void *memset(void *s, int c, size_t n) {
  unsigned char *d = (unsigned char *)s;
  for (size_t i = 0; i < n; i++)
    d[i] = (unsigned char)c;
  return s;
}

int memcmp(const void *s1, const void *s2, size_t n) {
  const unsigned char *a = (const unsigned char *)s1;
  const unsigned char *b = (const unsigned char *)s2;
  for (size_t i = 0; i < n; i++) {
    if (a[i] != b[i])
      return a[i] - b[i];
  }
  return 0;
}

// --- WinCE API (single-threaded stand-ins) ---------------------------

void InitializeCriticalSection(void *section) { (void)section; }
void EnterCriticalSection(void *section) { (void)section; }
void LeaveCriticalSection(void *section) { (void)section; }
void DeleteCriticalSection(void *section) { (void)section; }

static void *tls_value;

unsigned long TlsAlloc(void) { return 0; }
void *TlsGetValue(unsigned long index) {
  (void)index;
  return tls_value;
}
int TlsSetValue(unsigned long index, void *value) {
  (void)index;
  tls_value = value;
  return 1;
}
int TlsFree(unsigned long index) {
  (void)index;
  return 1;
}

long InterlockedCompareExchange(volatile long *dest, long exchange,
                                long comparand) {
  long prev = *dest;
  if (prev == comparand)
    *dest = exchange;
  return prev;
}

long InterlockedExchange(volatile long *dest, long value) {
  long prev = *dest;
  *dest = value;
  return prev;
}

// The builtins objects were compiled against dllimport declarations
// of the WinCE API, so they reference __imp_<name> as well as <name>.
// Provide the import pointers locally so the link does not warn
// LNK4217 (locally defined symbol imported) for each stub.
void *__imp_InitializeCriticalSection = (void *)InitializeCriticalSection;
void *__imp_EnterCriticalSection = (void *)EnterCriticalSection;
void *__imp_LeaveCriticalSection = (void *)LeaveCriticalSection;
void *__imp_DeleteCriticalSection = (void *)DeleteCriticalSection;
void *__imp_InterlockedCompareExchange = (void *)InterlockedCompareExchange;
void *__imp_InterlockedExchange = (void *)InterlockedExchange;

// Sleep is deliberately not stubbed: it resolves through coredll.lib
// (ordinal 496), which also satisfies the plain Sleep references from
// emutls/atomic.

// --- EHABI personality -----------------------------------------------
// Builtins objects carry .ARM.exidx entries referencing the compact
// model personality. The real implementation is libunwind's EHABI
// path (Phase 1d); until then, abort if an exception ever tries to
// unwind through builtins code in this C-only smoke test.

void __aeabi_unwind_cpp_pr0(void) { abort(); }
void __aeabi_unwind_cpp_pr1(void) { abort(); }
void __aeabi_unwind_cpp_pr2(void) { abort(); }
