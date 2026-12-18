#ifndef LLVM_LIBC_SRC_SYS_SECCOMP_LANDLOCK_ADD_RULE_H
#define LLVM_LIBC_SRC_SYS_SECCOMP_LANDLOCK_ADD_RULE_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int landlock_add_rule(int ruleset_fd, int rule_type, const void *rule_attr, unsigned flags);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SYS_SECCOMP_LANDLOCK_ADD_RULE_H
