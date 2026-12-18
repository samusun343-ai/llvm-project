#ifndef LLVM_LIBC_SRC_SCHED_UNSHARE_H
#define LLVM_LIBC_SRC_SCHED_UNSHARE_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int unshare(int flags);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SCHED_UNSHARE_H
