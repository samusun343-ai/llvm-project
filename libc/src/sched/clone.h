#ifndef LLVM_LIBC_SRC_SCHED_CLONE_H
#define LLVM_LIBC_SRC_SCHED_CLONE_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int clone(int (*fn)(void *), void *stack, int flags, void *arg, ...);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SCHED_CLONE_H
