#ifndef LLVM_LIBC_SRC_SYS_SECCOMP_LANDLOCK_RESTRICT_SELF_H
#define LLVM_LIBC_SRC_SYS_SECCOMP_LANDLOCK_RESTRICT_SELF_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int landlock_restrict_self(int ruleset_fd, unsigned flags);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SYS_SECCOMP_LANDLOCK_RESTRICT_SELF_H
