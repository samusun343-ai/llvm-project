#ifndef LLVM_LIBC_SRC_SYS_SECCOMP_LANDLOCK_CREATE_RULESET_H
#define LLVM_LIBC_SRC_SYS_SECCOMP_LANDLOCK_CREATE_RULESET_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
struct landlock_ruleset_attr;
int landlock_create_ruleset(const struct landlock_ruleset_attr *attr, unsigned size, unsigned flags);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SYS_SECCOMP_LANDLOCK_CREATE_RULESET_H
