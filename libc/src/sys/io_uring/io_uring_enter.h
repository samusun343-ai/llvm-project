#ifndef LLVM_LIBC_SRC_SYS_IO_URING_IO_URING_ENTER_H
#define LLVM_LIBC_SRC_SYS_IO_URING_IO_URING_ENTER_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
struct __kernel_timespec;
int io_uring_enter(int fd, unsigned to_submit, unsigned min_complete, unsigned flags, void *sig);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SYS_IO_URING_IO_URING_ENTER_H
