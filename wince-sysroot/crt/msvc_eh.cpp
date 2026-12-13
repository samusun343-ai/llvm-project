//===-- msvc_eh.cpp - C++ exceptions for the WinCE MSVC ABI ----*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Stages E1-E3 of design/msvc-eh-rtti.md: the Microsoft type system
// (ThrowInfo / CatchableType / TypeDescriptor name matching)
// transported over ARM EHABI landingpads.  This is not WinEH
// and not SEH: there are no funclets, no .pdata/.xdata handler
// tables and no OS dispatch.  libunwind drives the two-phase
// unwind through .exidx/.extab exactly as it does for the
// Itanium flavour; only the personality and the throw/catch
// runtime entry points differ.
//
// Pieces:
//   __wince_msvc_personality_v0  EHABI personality: parses the
//     LSDA (call-site / action / type tables), matches the
//     landingpad's TypeDescriptors against the thrown
//     ThrowInfo's CatchableTypeArray by decorated name, and
//     installs r0 = exception, r1 = selector (0 = cleanup).
//   _CxxThrowException           heap-copies the exception
//     object (the throw-side stack frame is gone before the
//     catch body runs in two-phase unwinding), wraps it in an
//     _Unwind_Control_Block and raises it.  A null object
//     pointer is rethrow of the currently handled exception.
//   __wince_msvc_begin_catch / __wince_msvc_end_catch /
//   __wince_msvc_get_exception_ptr
//     handled-exception stack, adjusted-pointer delivery, and
//     destruction/freeing when the last handler exits.
//   __wince_msvc_current_exception /
//   __wince_msvc_exception_ptr_addref /
//   __wince_msvc_exception_ptr_release /
//   __wince_msvc_rethrow_exception
//     the std::exception_ptr backing store for the libc++
//     Microsoft-ABI sysroot (its upstream MSVC implementation
//     is SEH-based and cannot be used here; see
//     libcxx/src/support/runtime/exception_pointer_wince.ipp).
//     An exception_ptr holds one reference on the exception
//     header; the object is destroyed when the last handler
//     and the last exception_ptr reference are both gone.
//
// Known deviations (documented, design/msvc-eh-rtti.md 4.2-3
// and 4.3): catch(T *) also catches a thrown const T * (the
// landingpad type table has no room for the pointee-const
// flag), and exception objects are 16-byte aligned (ThrowInfo
// carries no alignment; over-aligned exception types are not
// supported).  Foreign (Itanium-flavour or device) exceptions
// are never caught here, not even by catch(...): this
// personality runs cleanups for them and passes them through.
// Mixing flavours in one process is unsupported.
//
// This TU is compiled with -fno-exceptions; nothing here may
// throw.  Per-thread state uses emulated TLS (WinCE has no
// TlsAlloc), matching the rest of the sysroot: threads that
// were never registered with emutls share the default context.
//
//===----------------------------------------------------------------------===//

#include "msvc_eh_internal.h"

extern "C" void *malloc(__SIZE_TYPE__);
extern "C" void free(void *);
extern "C" [[noreturn]] void abort();

// std::terminate under its Microsoft-ABI name, defined in
// msvc_terminate.cpp unless the program provides its own.
void terminate();

namespace {

using wince_msvc_eh::CatchableType;
using wince_msvc_eh::ThrowInfo;
using wince_msvc_rtti::TypeDescriptor;
using wince_msvc_rtti::decorated_equal;

// ---- ARM EHABI unwind types (self-contained; no <unwind.h>) ----

typedef unsigned int UnwindState;
enum : UnwindState {
  US_VIRTUAL_UNWIND_FRAME = 0,
  US_UNWIND_FRAME_STARTING = 1,
  US_UNWIND_FRAME_RESUME = 2,
  US_ACTION_MASK = 3,
  US_FORCE_UNWIND = 8
};

enum UnwindReasonCode {
  URC_NO_REASON = 0,
  URC_FOREIGN_EXCEPTION_CAUGHT = 1,
  URC_FATAL_PHASE2_ERROR = 2,
  URC_FATAL_PHASE1_ERROR = 3,
  URC_NORMAL_STOP = 4,
  URC_END_OF_STACK = 5,
  URC_HANDLER_FOUND = 6,
  URC_INSTALL_CONTEXT = 7,
  URC_CONTINUE_UNWIND = 8,
  URC_FAILURE = 9
};

struct UnwindContext;
struct UnwindControlBlock {
  unsigned char exceptionClass[8];
  void (*exceptionCleanup)(UnwindReasonCode, UnwindControlBlock *);
  unsigned int unwinderCache[5];
  struct {
    unsigned int sp;
    unsigned int bitpattern[5];
  } barrierCache;
  unsigned int cleanupCache[4];
  struct {
    unsigned int fnstart;
    const unsigned int *ehtp;
    unsigned int additional;
    unsigned int reserved;
  } prCache;
  long long alignDummy;
} __attribute__((aligned(8)));

extern "C" UnwindReasonCode _Unwind_RaiseException(UnwindControlBlock *);
extern "C" void _Unwind_Resume(UnwindControlBlock *);
// libunwind's frame stepper for EHABI personalities: interprets
// this frame's unwind opcodes and advances the VRS to the
// caller.  EHABI 7.3/7.4 require the personality itself to do
// this before returning URC_CONTINUE_UNWIND -- libunwind's
// phase 1/2 loops call the personality again on whatever frame
// the VRS then describes, so returning CONTINUE without
// stepping re-presents the same frame forever (the QEMU wedge
// on every throw that crossed a cleanup or non-matching frame;
// a handler in the throwing frame itself worked).  This is
// exactly what libc++abi's __gxx_personality_v0 does through
// its continue_unwind helper.
extern "C" UnwindReasonCode __gnu_unwind_frame(UnwindControlBlock *,
                                                UnwindContext *);
extern "C" unsigned int _Unwind_GetLanguageSpecificData(UnwindContext *);
extern "C" unsigned int _Unwind_GetRegionStart(UnwindContext *);
extern "C" int _Unwind_VRS_Get(UnwindContext *, int, unsigned int, int,
                               void *);
extern "C" int _Unwind_VRS_Set(UnwindContext *, int, unsigned int, int,
                               void *);

unsigned int getGR(UnwindContext *context, int reg) {
  unsigned int value = 0;
  _Unwind_VRS_Get(context, 0 /*core*/, (unsigned int)reg, 0 /*uint32*/,
                  &value);
  return value;
}

void setGR(UnwindContext *context, int reg, unsigned int value) {
  _Unwind_VRS_Set(context, 0 /*core*/, (unsigned int)reg, 0 /*uint32*/,
                  &value);
}

// ---- exception object header ----

// "WMCEH\0\0\0": identifies exceptions thrown by this runtime.
// The Itanium flavour uses its own class; a foreign class here
// is never caught (cleanups only).
const unsigned char kExceptionClass[8] = {'W', 'M', 'C', 'E',
                                          'H', 0,   0,   0};

struct ExceptionHeader {
  UnwindControlBlock unwind;
  const ThrowInfo *throwInfo;
  void *object;     // heap copy of the exception object (16-byte aligned)
  void *objectBase; // malloc base behind object
  // Set by the personality when a handler matches: the catchable
  // form that matched and the adjusted pointer begin_catch
  // delivers (for a pointer exception, a pointer to
  // adjustedPointerSlot holding the adjusted pointer value).
  const CatchableType *matched;
  void *adjustedPtr;
  void *adjustedPointerSlot;
  int handlerCount; // active handlers for this exception
  int ptrRefCount;  // std::exception_ptr references
  bool rethrown;    // rethrown while handled: end_catch must not free
};

bool isNative(const UnwindControlBlock *unwind) {
  for (int i = 0; i < 8; ++i)
    if (unwind->exceptionClass[i] != kExceptionClass[i])
      return false;
  return true;
}

ExceptionHeader *headerOf(UnwindControlBlock *unwind) {
  return reinterpret_cast<ExceptionHeader *>(unwind);
}

[[noreturn]] void terminateNow() {
  terminate();
  abort();
}

// ---- per-thread state ----

struct HandledEntry {
  ExceptionHeader *header;
  HandledEntry *next;
};

struct EhGlobals {
  HandledEntry *handled; // stack of exceptions being handled
  int uncaughtCount;     // exceptions thrown and not yet caught
};

// Constant-initialized on purpose: no __tls_guard check on
// access, so the throw/catch path never depends on dynamic
// TLS initialization (pthread key creation, malloc) having
// run first in this thread.
thread_local EhGlobals g_globals = {};

void destroyException(ExceptionHeader *header) {
  if (header->throwInfo->cleanupFn)
    header->throwInfo->cleanupFn(header->object);
  free(header->objectBase);
  free(header);
}

// Destroy once neither a handler nor an exception_ptr holds
// the exception any more.
void maybeDestroyException(ExceptionHeader *header) {
  if (header->handlerCount == 0 && header->ptrRefCount == 0)
    destroyException(header);
}

void exceptionCleanup(UnwindReasonCode, UnwindControlBlock *unwind) {
  // Reached when unwinding ends without a handler (the throw
  // path terminates before this in practice) or on forced
  // unwind.  Destroy and free; never throw from here.
  destroyException(headerOf(unwind));
}

// ---- LSDA parsing ----

unsigned int readULEB128(const unsigned char *&p) {
  unsigned int result = 0;
  int shift = 0;
  for (;;) {
    unsigned char byte = *p++;
    if (shift < 32)
      result |= (unsigned int)(byte & 0x7f) << shift;
    if (!(byte & 0x80))
      return result;
    shift += 7;
  }
}

int readSLEB128(const unsigned char *&p) {
  int result = 0;
  int shift = 0;
  for (;;) {
    unsigned char byte = *p++;
    if (shift < 32)
      result |= (int)(byte & 0x7f) << shift;
    shift += 7;
    if (!(byte & 0x80)) {
      if (shift < 32 && (byte & 0x40))
        result |= -(1 << shift);
      return result;
    }
  }
}

struct Lsda {
  const unsigned char *callSiteTable;
  const unsigned char *actionTable;
  const unsigned char *typeTableBase; // entries grow downward from here
  unsigned int landingPadBase;
  bool valid;
};

Lsda parseLsda(unsigned int lsdaAddr, unsigned int regionStart) {
  Lsda lsda = {nullptr, nullptr, nullptr, regionStart, false};
  if (!lsdaAddr)
    return lsda;
  const unsigned char *p = reinterpret_cast<const unsigned char *>(lsdaAddr);
  unsigned char lpStartEncoding = *p++;
  if (lpStartEncoding != 0xff) { // DW_EH_PE_omit: use region start
    // Only the encodings LLVM emits for ARM EHABI are handled:
    // udata4 absolute or pcrel sdata4.  Anything else is a
    // corrupt/foreign table; fail closed (no handler).
    unsigned int value;
    __builtin_memcpy(&value, p, 4);
    p += 4;
    if (lpStartEncoding == 0x03) // DW_EH_PE_udata4
      lsda.landingPadBase = value;
    else if (lpStartEncoding == 0x1b) // DW_EH_PE_pcrel|sdata4
      lsda.landingPadBase = (unsigned int)(reinterpret_cast<__UINTPTR_TYPE__>(p - 4) +
                                           (int)value);
    else
      return lsda;
  }
  unsigned char ttypeEncoding = *p++;
  if (ttypeEncoding != 0xff) {
    unsigned int ttypeOffset = readULEB128(p);
    lsda.typeTableBase = p + ttypeOffset;
  }
  unsigned char callSiteEncoding = *p++;
  if (callSiteEncoding != 0x01) // DW_EH_PE_uleb128, the only form emitted
    return lsda;
  unsigned int callSiteLength = readULEB128(p);
  lsda.callSiteTable = p;
  lsda.actionTable = p + callSiteLength;
  lsda.valid = true;
  return lsda;
}

// Type table entry index is 1-based; the table grows downward
// from typeTableBase and each entry is a TARGET2 reference
// (stored value = target - entry address) to a TypeDescriptor,
// or 0 for catch(...).
const TypeDescriptor *typeTableEntry(const Lsda &lsda, unsigned int index) {
  const unsigned int *entry =
      reinterpret_cast<const unsigned int *>(lsda.typeTableBase) - index;
  unsigned int offset = *entry;
  if (!offset)
    return nullptr;
  // TARGET2 is a signed 32-bit displacement.
  return reinterpret_cast<const TypeDescriptor *>(
      reinterpret_cast<__UINTPTR_TYPE__>(entry) + (int)offset);
}

// Adjust the exception object address for a matched catchable
// form.  For a pointer exception the stored pointer value is
// adjusted instead and delivered through the slot.
void *adjustForMatch(ExceptionHeader *header, const CatchableType *matched) {
  const char *object = static_cast<const char *>(header->object);
  bool isPointerForm =
      matched->typeDescriptor->decorated[0] == '.' &&
      matched->typeDescriptor->decorated[1] == '?' &&
      matched->typeDescriptor->decorated[2] == 'P';
  // A virtual-base catchable form is located through the
  // vbptr: the vbtable entry is the offset of the virtual
  // base from the vbptr itself, and nonVirtualAdjustment is
  // the offset of the catchable subobject within that virtual
  // base (MicrosoftCXXABI::getCatchableTypeArray encodes
  // exactly those three fields).
  auto adjust = [matched](const char *base) {
    if (matched->offsetToVBPtr < 0)
      return base + matched->nonVirtualAdjustment;
    const int *vbtable = *reinterpret_cast<const int *const *>(
        base + matched->offsetToVBPtr);
    return base + matched->offsetToVBPtr +
           vbtable[matched->vbTableIndex / 4] +
           matched->nonVirtualAdjustment;
  };
  if (isPointerForm) {
    const char *pointee = *reinterpret_cast<const char *const *>(object);
    const char *adjusted = pointee ? adjust(pointee) : pointee;
    header->adjustedPointerSlot = const_cast<char *>(adjusted);
    return &header->adjustedPointerSlot;
  }
  return const_cast<char *>(adjust(object));
}

const CatchableType *findMatch(const ThrowInfo *throwInfo,
                               const TypeDescriptor *catchType) {
  const auto *array = throwInfo->catchableTypeArray;
  for (int i = 0; i < array->numEntries; ++i) {
    const CatchableType *entry = array->entries[i];
    if (decorated_equal(entry->typeDescriptor, catchType))
      return entry;
  }
  return nullptr;
}

struct ScanResult {
  unsigned int landingPad; // 0 = nothing in this frame
  int selector;            // >0 catch, 0 cleanup
  const CatchableType *matched;
};

ScanResult scanLsda(const Lsda &lsda, unsigned int ip,
                    ExceptionHeader *header /*null for foreign*/) {
  ScanResult result = {0, 0, nullptr};
  if (!lsda.valid)
    return result;
  const unsigned char *p = lsda.callSiteTable;
  while (p < lsda.actionTable) {
    unsigned int start = readULEB128(p);
    unsigned int length = readULEB128(p);
    unsigned int landingPad = readULEB128(p);
    unsigned int action = readULEB128(p);
    if (ip < lsda.landingPadBase + start ||
        ip >= lsda.landingPadBase + start + length)
      continue;
    if (!landingPad)
      return result; // no landing pad for this call site
    result.landingPad = lsda.landingPadBase + landingPad;
    if (!action)
      return result; // cleanup only
    const unsigned char *actionPtr = lsda.actionTable + action - 1;
    for (;;) {
      int typeIndex = readSLEB128(actionPtr);
      const unsigned char *nextAction = actionPtr;
      int nextOffset = readSLEB128(actionPtr);
      if (typeIndex > 0) {
        // Catch handler.  Foreign exceptions are never caught,
        // not even by catch(...).
        if (header) {
          const TypeDescriptor *catchType =
              typeTableEntry(lsda, (unsigned int)typeIndex);
          if (!catchType) {
            result.selector = typeIndex; // catch(...)
            result.matched = header->throwInfo->catchableTypeArray->entries[0];
            return result;
          }
          if (const CatchableType *matched =
                  findMatch(header->throwInfo, catchType)) {
            result.selector = typeIndex;
            result.matched = matched;
            return result;
          }
        }
      } else if (typeIndex == 0) {
        return result; // cleanup action
      }
      // Negative typeIndex: exception specification filter.
      // The frontend does not generate these for this flavour;
      // treat as no match and keep scanning the action chain.
      if (!nextOffset)
        break;
      actionPtr = nextAction + nextOffset;
    }
    // Actions exhausted without a match: this frame has a
    // landing pad but nothing to do for this exception.  Keep
    // unwinding rather than landing for a cleanup that the
    // action chain did not ask for.
    result.landingPad = 0;
    return result;
  }
  return result;
}

} // namespace

extern "C" UnwindReasonCode
__wince_msvc_personality_v0(UnwindState state, UnwindControlBlock *unwind,
                            UnwindContext *context) {
  bool native = isNative(unwind);
  bool forceUnwind = (state & US_FORCE_UNWIND) != 0;
  // Forced unwinding runs cleanups only; it never catches.
  ExceptionHeader *header =
      (native && !forceUnwind) ? headerOf(unwind) : nullptr;

  unsigned int ip = getGR(context, 15) & ~1u;
  // The return address points past the call instruction; step
  // back into the call site (one byte works for both ARM and
  // Thumb call instructions).  In the resume state the IP is
  // already the landing pad / resume point.
  if ((state & US_ACTION_MASK) != US_UNWIND_FRAME_RESUME && ip >= 1)
    ip -= 1;

  Lsda lsda = parseLsda(_Unwind_GetLanguageSpecificData(context),
                        _Unwind_GetRegionStart(context));
  ScanResult scan = scanLsda(lsda, ip, header);

  // Step the VRS to the caller frame, then tell libunwind to
  // keep going (see __gnu_unwind_frame above).  End of stack
  // and step failure propagate as-is, matching
  // __gxx_personality_v0: phase 1 turns them into a fatal
  // phase-1 error, which _CxxThrowException turns into
  // terminate for an uncaught exception.
  auto continueUnwind = [unwind, context]() {
    UnwindReasonCode stepped = __gnu_unwind_frame(unwind, context);
    return stepped == URC_NO_REASON ? URC_CONTINUE_UNWIND : stepped;
  };

  switch (state & US_ACTION_MASK) {
  case US_VIRTUAL_UNWIND_FRAME:
    // Phase 1: report whether this frame handles the exception.
    // EHABI 7.3.5: the personality records the handler frame's
    // SP in the barrier cache; libunwind checks phase 2 stops
    // at that frame.
    if (scan.selector > 0) {
      unwind->barrierCache.sp = getGR(context, 13);
      return URC_HANDLER_FOUND;
    }
    return continueUnwind();
  case US_UNWIND_FRAME_STARTING:
    // Phase 2, first visit: land if there is a handler or a
    // cleanup to run in this frame.
    if (!scan.landingPad)
      return continueUnwind();
    if (header && scan.matched) {
      header->matched = scan.matched;
      header->adjustedPtr = adjustForMatch(header, scan.matched);
    }
    setGR(context, 0, (unsigned int)reinterpret_cast<__UINTPTR_TYPE__>(unwind));
    setGR(context, 1, (unsigned int)scan.selector);
    setGR(context, 15, scan.landingPad | (getGR(context, 15) & 1u));
    return URC_INSTALL_CONTEXT;
  case US_UNWIND_FRAME_RESUME:
    // Phase 2 after a cleanup in this frame resumed unwinding:
    // nothing more to do here, but the VRS still describes
    // this frame, so step to the caller before continuing.
    return continueUnwind();
  default:
    return URC_FAILURE;
  }
}

namespace {

// Heap-copy the exception object and wrap it in a header, as
// _CxxThrowException needs (the throw-side stack frame is
// gone before the catch body runs) and as
// __wince_msvc_make_exception_ptr needs (the source object
// may be a temporary).  Terminates on allocation failure,
// like the throw path.
ExceptionHeader *copyExceptionObject(void *object,
                                     const ThrowInfo *throwInfo) {
  const CatchableType *mostDerived =
      throwInfo->catchableTypeArray->entries[0];
  // 16-byte alignment: ThrowInfo carries no alignment for the
  // exception type (known deviation for over-aligned types).
  __SIZE_TYPE__ size = (__SIZE_TYPE__)mostDerived->size;
  void *base = malloc(size + 16);
  if (!base)
    terminateNow();
  void *objectCopy = reinterpret_cast<void *>(
      (reinterpret_cast<__UINTPTR_TYPE__>(base) + 16) & ~(__UINTPTR_TYPE__)15);
  if (mostDerived->copyCtor) {
    typedef void (*CopyCtorFn)(void *, const void *);
    // If the copy constructor throws, that exception propagates
    // instead (the allocation leaks on that path; the language
    // rules call for terminate only when the catch-parameter
    // copy throws, which the frontend guards separately).
    reinterpret_cast<CopyCtorFn>(mostDerived->copyCtor)(objectCopy, object);
  } else {
    __builtin_memcpy(objectCopy, object, size);
  }

  ExceptionHeader *header =
      static_cast<ExceptionHeader *>(malloc(sizeof(ExceptionHeader)));
  if (!header)
    terminateNow();
  __builtin_memset(header, 0, sizeof(*header));
  __builtin_memcpy(header->unwind.exceptionClass, kExceptionClass, 8);
  header->unwind.exceptionCleanup = &exceptionCleanup;
  header->throwInfo = throwInfo;
  header->object = objectCopy;
  header->objectBase = base;
  header->matched = mostDerived;
  header->adjustedPtr = objectCopy;
  return header;
}

} // namespace

extern "C" void _CxxThrowException(void *object, const ThrowInfo *throwInfo) {
  EhGlobals &globals = g_globals;
  if (!object) {
    // Rethrow: raise the exception currently being handled.
    // The extra handlerCount reference is owned by the
    // in-flight rethrow: end_catch running as unwinding leaves
    // the original handler must not destroy the exception, and
    // the next begin_catch takes the reference over.
    HandledEntry *handled = globals.handled;
    if (!handled)
      terminateNow(); // rethrow with no active exception
    ExceptionHeader *header = handled->header;
    header->rethrown = true;
    ++header->handlerCount;
    ++globals.uncaughtCount;
    UnwindReasonCode reason = _Unwind_RaiseException(&header->unwind);
    (void)reason;
    terminateNow(); // uncaught: no handler found
  }

  ExceptionHeader *header = copyExceptionObject(object, throwInfo);

  ++globals.uncaughtCount;
  UnwindReasonCode reason = _Unwind_RaiseException(&header->unwind);
  (void)reason;
  terminateNow(); // uncaught: no handler found
}

extern "C" void *__wince_msvc_get_exception_ptr(void *exn) {
  ExceptionHeader *header = headerOf(static_cast<UnwindControlBlock *>(exn));
  return header->adjustedPtr;
}

extern "C" void *__wince_msvc_begin_catch(void *exn) {
  ExceptionHeader *header = headerOf(static_cast<UnwindControlBlock *>(exn));
  EhGlobals &globals = g_globals;
  if (globals.uncaughtCount > 0)
    --globals.uncaughtCount;
  if (header->rethrown) {
    // Take over the reference the in-flight rethrow owned
    // instead of adding a new one (see _CxxThrowException).
    header->rethrown = false;
  } else {
    ++header->handlerCount;
  }
  HandledEntry *entry =
      static_cast<HandledEntry *>(malloc(sizeof(HandledEntry)));
  if (!entry)
    terminateNow();
  entry->header = header;
  entry->next = globals.handled;
  globals.handled = entry;
  return header->adjustedPtr;
}

extern "C" void __wince_msvc_end_catch() {
  EhGlobals &globals = g_globals;
  HandledEntry *entry = globals.handled;
  if (!entry)
    terminateNow(); // end_catch without begin_catch
  globals.handled = entry->next;
  ExceptionHeader *header = entry->header;
  free(entry);
  --header->handlerCount;
  maybeDestroyException(header);
}

// ---- std::exception_ptr backing store ----
//
// The opaque pointer a std::exception_ptr carries in this
// flavour is the ExceptionHeader itself.  These entry points
// are called only from libc++'s exception_pointer_wince.ipp;
// they are plain (unsynchronized) refcount operations, like
// the rest of this runtime.  current_exception outside a
// handler returns null, as the standard requires.

// std::make_exception_ptr backing: copy the object (the
// ThrowInfo comes from the __GetExceptionInfo builtin in the
// caller's TU) into a fresh header holding one exception_ptr
// reference, without throwing it.
extern "C" void *__wince_msvc_make_exception_ptr(void *object,
                                                 const void *throwInfo) {
  if (!object || !throwInfo)
    return nullptr;
  ExceptionHeader *header = copyExceptionObject(
      object, static_cast<const ThrowInfo *>(throwInfo));
  header->ptrRefCount = 1;
  return header;
}

extern "C" void *__wince_msvc_current_exception() {
  HandledEntry *handled = g_globals.handled;
  if (!handled)
    return nullptr;
  ++handled->header->ptrRefCount;
  return handled->header;
}

extern "C" void __wince_msvc_exception_ptr_addref(void *ptr) {
  if (ptr)
    ++static_cast<ExceptionHeader *>(ptr)->ptrRefCount;
}

extern "C" void __wince_msvc_exception_ptr_release(void *ptr) {
  if (!ptr)
    return;
  ExceptionHeader *header = static_cast<ExceptionHeader *>(ptr);
  --header->ptrRefCount;
  maybeDestroyException(header);
}

extern "C" [[noreturn]] void __wince_msvc_rethrow_exception(void *ptr) {
  if (!ptr)
    terminateNow(); // rethrow_exception of a null exception_ptr
  ExceptionHeader *header = static_cast<ExceptionHeader *>(ptr);
  // The in-flight reference is taken over by the next
  // begin_catch (the rethrown flag), exactly as for a plain
  // rethrow in _CxxThrowException; the exception_ptr's own
  // reference is separate and keeps the object alive even
  // when no handler is active at rethrow time.
  header->rethrown = true;
  ++header->handlerCount;
  ++g_globals.uncaughtCount;
  UnwindReasonCode reason = _Unwind_RaiseException(&header->unwind);
  (void)reason;
  terminateNow(); // uncaught: no handler found
}

// std::uncaught_exceptions() / std::uncaught_exception() under
// their Microsoft-ABI names, plus the C name libc++'s MSVC
// exception support expects.
extern "C" int __uncaught_exceptions() { return g_globals.uncaughtCount; }

namespace std {
int uncaught_exceptions() noexcept { return g_globals.uncaughtCount; }
bool uncaught_exception() noexcept { return g_globals.uncaughtCount > 0; }
} // namespace std
