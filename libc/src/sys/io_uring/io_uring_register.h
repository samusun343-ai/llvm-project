#ifndef LLVM_LIBC_SRC_SYS_IO_URING_IO_URING_REGISTER_H
#define LLVM_LIBC_SRC_SYS_IO_URING_IO_URING_REGISTER_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int io_uring_register(int fd, unsigned opcode, void *arg, unsigned nr_args);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SYS_IO_URING_IO_URING_REGISTER_H
