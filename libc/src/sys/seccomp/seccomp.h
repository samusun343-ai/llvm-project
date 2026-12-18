#ifndef LLVM_LIBC_SRC_SYS_SECCOMP_SECCOMP_H
#define LLVM_LIBC_SRC_SYS_SECCOMP_SECCOMP_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int seccomp(unsigned operation, unsigned flags, void *args);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SYS_SECCOMP_SECCOMP_H
