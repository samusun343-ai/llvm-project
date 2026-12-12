/* STUBS ONLY -- NOT a real exception runtime.
 *
 * These satisfy the undefined symbols of ehabi_cxx.cpp so the EHABI
 * smoke can link and be statically checked (.exidx/.extab layout,
 * personality references, sorting, __exidx_start/__exidx_end).
 * They do not unwind anything; the resulting binary must not be
 * run expecting throw/catch to work. The real implementations
 * come from libunwind (Phase 1d-4) and libc++abi (Phase 1d-5/3a).
 */
void __gxx_personality_v0(void) {}
void __aeabi_unwind_cpp_pr0(void) {}
void __aeabi_unwind_cpp_pr1(void) {}
void __aeabi_unwind_cpp_pr2(void) {}

void *__cxa_allocate_exception(unsigned long size) {
  (void)size;
  return 0;
}
void __cxa_throw(void *ex, void *info, void (*dest)(void *)) {
  (void)ex;
  (void)info;
  (void)dest;
  for (;;) {
  }
}
void *__cxa_begin_catch(void *ex) { return ex; }
void __cxa_end_catch(void) {}
void __cxa_end_cleanup(void) {}
void __cxa_rethrow(void) {
  for (;;) {
  }
}
void __cxa_call_terminate(void *ex) {
  (void)ex;
  for (;;) {
  }
}
void _ZSt9terminatev(void) {
  for (;;) {
  }
}

/* typeinfo for int, referenced by the catch(int) LSDA entry via a
 * TARGET2 relocation. Contents are irrelevant for the static
 * check; the real object comes from libc++abi. */
char _ZTIi[16];
