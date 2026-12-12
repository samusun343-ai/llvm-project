//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//
//  This file implements the storage for the "Caught Exception Stack"
//  https://itanium-cxx-abi.github.io/cxx-abi/abi-eh.html#cxx-exc-stack
//
//===----------------------------------------------------------------------===//

#include "cxa_exception.h"

#include <__thread/support.h>

#if defined(__WINCE__)
// Cross-image exceptions (stage D2, wince-sysroot/crt/unwind_hub.h):
// when this libc++abi copy is linked into a DLL registered with the
// exe unwind hub, __cxa_eh_globals must be the exe's instance, or
// caught/propagating stacks, rethrow and uncaught_exceptions()
// split per image.  crt0_dll.c defines the weak bridge; in the exe
// (and in a DLL with no hub) it is absent or reports no delegation
// and the per-image storage below is used unchanged.  Delegating
// __cxa_get_globals_fast may materialise the exe's thread_local
// globals earlier than the fast contract promises; every caller
// already handles a globals block whose caughtExceptions is null,
// so this is observable only as "not null sooner".
extern "C" __attribute__((weak)) int
__wince_eh_globals_delegate(void **out);
namespace {
__cxxabiv1::__cxa_eh_globals *wince_delegated_globals() {
    void *out = nullptr;
    if (__wince_eh_globals_delegate != nullptr &&
        __wince_eh_globals_delegate(&out))
        return static_cast<__cxxabiv1::__cxa_eh_globals *>(out);
    return nullptr;
}
} // namespace
#define WINCE_EH_GLOBALS_DELEGATE()                                            \
    if (__cxxabiv1::__cxa_eh_globals *delegated = wince_delegated_globals())               \
        return delegated
#else
#define WINCE_EH_GLOBALS_DELEGATE() ((void)0)
#endif

#if defined(_LIBCXXABI_HAS_NO_THREADS)

namespace __cxxabiv1 {
extern "C" {
    static __cxa_eh_globals eh_globals;
    __cxa_eh_globals *__cxa_get_globals() {
        WINCE_EH_GLOBALS_DELEGATE();
        return &eh_globals;
    }
    __cxa_eh_globals *__cxa_get_globals_fast() {
        WINCE_EH_GLOBALS_DELEGATE();
        return &eh_globals;
    }
} // extern "C"
} // namespace __cxxabiv1

#elif __has_feature(cxx_thread_local)

namespace __cxxabiv1 {
namespace {
    __cxa_eh_globals *__globals() {
        static thread_local __cxa_eh_globals eh_globals;
        return &eh_globals;
    }
} // namespace

extern "C" {
    __cxa_eh_globals *__cxa_get_globals() {
        WINCE_EH_GLOBALS_DELEGATE();
        return __globals();
    }
    __cxa_eh_globals *__cxa_get_globals_fast() {
        WINCE_EH_GLOBALS_DELEGATE();
        return __globals();
    }
} // extern "C"
} // namespace __cxxabiv1

#else

#include "abort_message.h"
#include "fallback_malloc.h"

#if defined(__ELF__) && defined(_LIBCXXABI_LINK_PTHREAD_LIB)
#pragma comment(lib, "pthread")
#endif

//  In general, we treat all threading errors as fatal.
//  We cannot call std::terminate() because that will in turn
//  call __cxa_get_globals() and cause infinite recursion.

namespace __cxxabiv1 {
namespace {
    std::__libcpp_tls_key key_;
    constinit std::__libcpp_exec_once_flag flag_ = _LIBCPP_EXEC_ONCE_INITIALIZER;

    void _LIBCPP_TLS_DESTRUCTOR_CC destruct_(void *p) {
        __free_with_fallback(p);
        if (0 != std::__libcpp_tls_set(key_, NULL))
            __abort_message("cannot zero out thread value for __cxa_get_globals()");
    }

    void construct_() {
        if (0 != std::__libcpp_tls_create(&key_, destruct_))
            __abort_message("cannot create thread specific key for __cxa_get_globals()");
    }
} // namespace

extern "C" {
    __cxa_eh_globals *__cxa_get_globals() {
        WINCE_EH_GLOBALS_DELEGATE();
        // Try to get the globals for this thread
        __cxa_eh_globals *retVal = __cxa_get_globals_fast();

        // If this is the first time we've been asked for these globals, create them
        if (NULL == retVal) {
            retVal = static_cast<__cxa_eh_globals*>(
                __calloc_with_fallback(1, sizeof(__cxa_eh_globals)));
            if (NULL == retVal)
                __abort_message("cannot allocate __cxa_eh_globals");
            if (0 != std::__libcpp_tls_set(key_, retVal))
               __abort_message("std::__libcpp_tls_set failure in __cxa_get_globals()");
        }
        return retVal;
    }

    // Note that this implementation will reliably return NULL if not
    // preceded by a call to __cxa_get_globals().  This is an extension
    // to the Itanium ABI and is taken advantage of in several places in
    // libc++abi.
    __cxa_eh_globals *__cxa_get_globals_fast() {
        WINCE_EH_GLOBALS_DELEGATE();
        // First time through, create the key.
        if (0 != std::__libcpp_execute_once(&flag_, construct_))
            __abort_message("execute once failure in __cxa_get_globals_fast()");
        return static_cast<__cxa_eh_globals*>(std::__libcpp_tls_get(key_));
    }
} // extern "C"
} // namespace __cxxabiv1

#endif
