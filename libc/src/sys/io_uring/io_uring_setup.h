#ifndef LLVM_LIBC_SRC_SYS_IO_URING_IO_URING_SETUP_H
#define LLVM_LIBC_SRC_SYS_IO_URING_IO_URING_SETUP_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
struct io_uring_params;
int io_uring_setup(unsigned entries, struct io_uring_params *params);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SYS_IO_URING_IO_URING_SETUP_H
