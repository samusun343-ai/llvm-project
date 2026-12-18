#ifndef LLVM_LIBC_SRC_UNISTD_WINCE_FORK_BROKER_CLOSE_H
#define LLVM_LIBC_SRC_UNISTD_WINCE_FORK_BROKER_CLOSE_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int wince_fork_broker_close(int pid, int fd);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_UNISTD_WINCE_FORK_BROKER_CLOSE_H
