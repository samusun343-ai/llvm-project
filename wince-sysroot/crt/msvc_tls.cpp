//===-- msvc_tls.cpp - dynamic TLS init (WinCE MSVC ABI) ------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// The Microsoft-ABI dynamic thread_local initialization
// contract clang generates for this flavour:
//
//   __tls_guard                  thread_local byte, 0 until
//                                this thread's dynamic TLS
//                                initializers have run; every
//                                thread_local access checks it
//   __dyn_tls_on_demand_init()   called on first access in a
//                                thread; runs the .CRT$XDU
//                                initializer pointers
//   __dyn_tls_init(h, r, p)      the CRT thread-attach entry
//                                point (/include:__dyn_tls_init
//                                in objects with dynamic TLS
//                                initializers pulls this TU in)
//   __tlregdtor(fn)              registers a thread_local
//                                destructor for this thread
//
// TLS itself is emulated (emutls, as everywhere on WinCE), so
// __tls_guard is an emutls variable.  Per-thread runtime
// state (init state + destructor list) hangs off a pthread
// key instead of thread_local variables: accessing a
// thread_local from this TU would itself emit the guard
// check and recurse into __dyn_tls_on_demand_init.  The one
// unavoidable access, setting __tls_guard, recurses exactly
// once and the nested call returns on the pthread-key state.
//
// Destructors run in reverse registration order at thread
// exit through the pthread key destructor (before emutls
// unregistration, so they may still access thread_local
// storage), and for the main thread through an atexit
// handler registered on first use.
//
//===----------------------------------------------------------------------===//

extern "C" void *malloc(__SIZE_TYPE__);
extern "C" void free(void *);
extern "C" int atexit(void (*fn)());

// pthread surface used here (types match the sysroot
// pthread.h: both are unsigned int).
typedef unsigned int pthread_key_t;
typedef unsigned int pthread_once_t;
extern "C" int pthread_once(pthread_once_t *once_control,
                            void (*init_routine)());
extern "C" int pthread_key_create(pthread_key_t *key,
                                  void (*destructor)(void *));
extern "C" void *pthread_getspecific(pthread_key_t key);
extern "C" int pthread_setspecific(pthread_key_t key, const void *value);

// The initializer makes this a definition; a bare
// extern "C" thread_local declaration would not emit the
// emutls control variable (__emutls_v.__tls_guard).
extern "C" thread_local unsigned char __tls_guard = 0;

namespace {

typedef void (*void_fn)();

struct DtorNode {
  void_fn fn;
  DtorNode *next;
};

struct TlsState {
  int init_state; // 0 = not run, 1 = running, 2 = done
  DtorNode *dtors;
};

pthread_key_t tls_key;
pthread_once_t tls_once = 0;

// .CRT$XDU initializer range, bracketed by sentinels in
// .CRT$XDA/.CRT$XDZ (LLD COFF orders .CRT$X?? chunks
// lexicographically; same mechanism as crt0's .CRT$XC range).
__attribute__((section(".CRT$XDA"), used)) void_fn xd_a = nullptr;
__attribute__((section(".CRT$XDZ"), used)) void_fn xd_z = nullptr;

void run_dtors(void *value) {
  TlsState *state = static_cast<TlsState *>(value);
  if (!state)
    return;
  // Detach the list first: a destructor may register more
  // destructors (by constructing another thread_local), and
  // those must run too, in their own round.
  while (state->dtors) {
    DtorNode *node = state->dtors;
    state->dtors = node->next;
    void_fn fn = node->fn;
    free(node);
    fn();
  }
}

void destroy_state(void *value) {
  run_dtors(value);
  free(value);
  // The key value is already cleared by the pthread layer
  // before the destructor runs; a destructor that accesses a
  // thread_local again re-enters __dyn_tls_on_demand_init,
  // which allocates a fresh state and re-runs the
  // initializers.  That is the documented MSVC-shaped
  // behaviour for resurrection during thread exit.
}

void run_main_dtors() {
  // atexit handler: runs on the main thread at exit, where
  // the pthread key destructor never fires.  For worker
  // threads the list is already empty by then (and this
  // handler reads the main thread's own state regardless).
  run_dtors(pthread_getspecific(tls_key));
}

void create_key() {
  pthread_key_create(&tls_key, &destroy_state);
  atexit(&run_main_dtors);
}

TlsState *state_for_thread() {
  pthread_once(&tls_once, &create_key);
  TlsState *state = static_cast<TlsState *>(pthread_getspecific(tls_key));
  if (!state) {
    state = static_cast<TlsState *>(malloc(sizeof(TlsState)));
    if (!state)
      return nullptr;
    state->init_state = 0;
    state->dtors = nullptr;
    pthread_setspecific(tls_key, state);
  }
  return state;
}

} // namespace

extern "C" void __dyn_tls_on_demand_init() {
  TlsState *state = state_for_thread();
  if (!state || state->init_state != 0)
    return;
  state->init_state = 1;
  // Setting the guard makes nested thread_local accesses
  // (from the initializers themselves) take the fast path.
  // This store's own guard check recurses into this function
  // once; the nested call sees init_state == 1 and returns.
  __tls_guard = 1;
  for (void_fn *p = &xd_a + 1; p < &xd_z; ++p)
    if (*p)
      (*p)();
  state->init_state = 2;
}

extern "C" void __dyn_tls_init(void * /*dll_handle*/,
                               unsigned int reason,
                               void * /*reserved*/) {
  // DLL_PROCESS_ATTACH (1) / DLL_THREAD_ATTACH (2): the CRT
  // does not call this on WinCE (initialization is
  // on-demand), but provide the entry point the objects
  // /include, with the same semantics if it ever is called.
  if (reason == 1 || reason == 2)
    __dyn_tls_on_demand_init();
}

extern "C" int __tlregdtor(void (*fn)()) {
  TlsState *state = state_for_thread();
  if (!state)
    return -1;
  DtorNode *node = static_cast<DtorNode *>(malloc(sizeof(DtorNode)));
  if (!node)
    return -1;
  node->fn = fn;
  node->next = state->dtors;
  state->dtors = node;
  return 0;
}
