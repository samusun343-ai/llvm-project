// WinCE EHABI smoke: C++ exception code must produce generic-model
// .extab entries (personality prel31 + LSDA handler data with
// TARGET2 typeinfo references), and COMDAT (template/inline)
// functions must get associative .exidx/.extab sections.
//
// This is a compile/link/static-check sample only. The personality
// and __cxa_* symbols are satisfied by ehabi_stubs.c, which are NOT
// a real unwinder/runtime; do not run this binary expecting
// throw/catch to work. Real libunwind/libc++abi is Phase 1d-4/1d-5.

extern "C" int ehabi_c_z(int);
extern "C" int ehabi_c_a(int);
extern "C" int ehabi_c_leaf(int);

// Defined by the linker (LLD synthetic symbols for WinCE).
extern "C" char __exidx_start;
extern "C" char __exidx_end;

volatile int ehabi_cxx_sink;

struct Guard {
  int v;
  explicit Guard(int x) : v(x) {}
  ~Guard() { ehabi_cxx_sink = v; }
};

template <typename T> __attribute__((noinline)) T ehabi_tmpl(T x) {
  Guard g((int)x);
  if (x < 0)
    throw 42;
  return x + 1;
}

inline __attribute__((always_inline)) int ehabi_inline(int x) {
  return ehabi_c_leaf(x) * 2;
}

__attribute__((noinline)) int ehabi_cxx_thrower(int x) {
  Guard g(x);
  if (x == 13)
    throw x;
  return ehabi_tmpl<int>(x) + ehabi_inline(x);
}

__attribute__((noinline)) int ehabi_cxx_catcher(int x) {
  try {
    return ehabi_cxx_thrower(x) + ehabi_c_z(x) + ehabi_c_a(x);
  } catch (int e) {
    return e;
  } catch (...) {
    return -1;
  }
}

extern "C" int WinMainCRTStartup() {
  // The table must be non-empty and start before end; the static
  // check (check_ehabi.py) verifies the exact bounds and ordering.
  if (&__exidx_start >= &__exidx_end)
    return 1;
  return ehabi_cxx_catcher(3) == 0;
}
