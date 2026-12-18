#ifndef LLVM_LIBC_SRC_UNISTD_WINCE_FORK_BROKER_EXEC_H
#define LLVM_LIBC_SRC_UNISTD_WINCE_FORK_BROKER_EXEC_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int wince_fork_broker_exec(int pid, const char *path, char *const *argv, char *const *envp);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_UNISTD_WINCE_FORK_BROKER_EXEC_H
