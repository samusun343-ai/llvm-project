#ifndef LLVM_LIBC_SRC_UNISTD_WINCE_FORK_BROKER_DUP2_H
#define LLVM_LIBC_SRC_UNISTD_WINCE_FORK_BROKER_DUP2_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int wince_fork_broker_dup2(int pid, int oldfd, int newfd);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_UNISTD_WINCE_FORK_BROKER_DUP2_H
