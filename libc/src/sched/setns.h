#ifndef LLVM_LIBC_SRC_SCHED_SETNS_H
#define LLVM_LIBC_SRC_SCHED_SETNS_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int setns(int fd, int nstype);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SCHED_SETNS_H
